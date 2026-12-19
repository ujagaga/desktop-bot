#!/usr/bin/env python3

"""Face recognition server: browser UI, snapshot recognition, and enrollment.

Pipeline: YuNet detect -> 5-point align -> SFace embed -> cosine match.
Known faces live in faces/<name>/*.jpg and are all matched together.

The browser UI has no login: it is meant for the home LAN only.

GET  /                 face list and upload form
GET  /maxibot          MaxiBot camera stream and head controls
POST /maxibot/command  CSRF token + cmd -> MaxiBot console reply (proxied to the robot's /command)
POST /recognize        API key + image (raw body or multipart) -> recognized names
POST /enroll           API key, or CSRF token from the page, + image + name -> enrollment
"""

import io
import pathlib
import re
from hmac import compare_digest
from uuid import uuid4

import appsettings
from helper import csrf_token, decode, image_from_request, list_people, thumbnail_bytes

import cv2
import numpy as np
import requests
from flask import Flask, jsonify, render_template, request, session, abort, send_file

MODELS = pathlib.Path(__file__).parent / "models"
FACES = pathlib.Path(__file__).parent / "faces"
COSINE_THRESHOLD = 0.363  # OpenCV's recommended SFace threshold
NAME_RE = re.compile(r"[\w-]{1,32}")  # a name becomes a directory name; \w takes č, ć, š, ž, đ

detector = cv2.FaceDetectorYN_create(
    str(MODELS / "face_detection_yunet_2023mar.onnx"), "", (320, 320),
    score_threshold=0.6, nms_threshold=0.3, top_k=5000,
)
recognizer = cv2.FaceRecognizerSF_create(
    str(MODELS / "face_recognition_sface_2021dec.onnx"), "",
)


def embed(img, face):
    """Align a detected face and return its L2-normalized 128-d embedding."""
    feature = recognizer.feature(recognizer.alignCrop(img, face))
    return feature.flatten() / np.linalg.norm(feature)


# YuNet misses large, close faces at full camera resolution; detect on a copy this wide.
DETECT_SIZE = 320


def detect(img):
    """Faces as YuNet rows (box, 5 landmarks, score) in full-image coordinates."""
    scale = min(1.0, DETECT_SIZE / max(img.shape[:2]))
    small = cv2.resize(img, None, fx=scale, fy=scale, interpolation=cv2.INTER_AREA) if scale < 1 else img
    detector.setInputSize((small.shape[1], small.shape[0]))
    _, faces = detector.detect(small)
    if faces is None:
        return np.empty((0, 15), np.float32)
    faces[:, :14] /= scale
    return faces


def load_faces():
    """Embed every image under faces/<name>/ into a list of (name, vector)."""
    entries = []
    for person in sorted(FACES.glob("*")):
        if not person.is_dir():
            continue
        for path in sorted(person.iterdir()):
            img = cv2.imread(str(path))
            if img is None:
                print(f"skip {path}: not a readable image")
                continue
            faces = detect(img)
            if len(faces) != 1:
                print(f"skip {path}: found {len(faces)} faces, want exactly 1")
                continue
            entries.append((person.name, embed(img, faces[0])))
    print(f"{len(entries)} images across {len({n for n, _ in entries})} people")
    return entries


def best_match(vector):
    entries = KNOWN_FACES
    if not entries:
        return None
    scores = np.array([v for _, v in entries], np.float32) @ vector
    i = int(np.argmax(scores))
    if scores[i] < COSINE_THRESHOLD:
        return None
    return entries[i][0], float(scores[i])


KNOWN_FACES = load_faces()

app = Flask(__name__)
app.config.update(
    SECRET_KEY=appsettings.SECRET_KEY,
    MAX_CONTENT_LENGTH=10 * 1024 * 1024,
    SESSION_COOKIE_HTTPONLY=True,
    SESSION_COOKIE_SAMESITE="Lax",
)
if not all((appsettings.API_KEY, appsettings.SECRET_KEY)):
    raise RuntimeError("Configure API_KEY and SECRET_KEY in appsettings.py")

app.jinja_env.globals["csrf_token"] = csrf_token
ROBOT_HOST = getattr(appsettings, "ROBOT_HOST", "192.168.1.110")


@app.before_request
def protect_requests():
    if request.endpoint == "recognize" or (
        request.endpoint == "enroll" and "X-API-Key" in request.headers
    ):
        supplied = request.headers.get("X-API-Key", "")
        if not compare_digest(supplied.encode(), appsettings.API_KEY.encode()):
            return jsonify(error="invalid or missing API key"), 401
    elif request.method == "POST":
        supplied = request.headers.get("X-CSRF-Token") or request.form.get("csrf_token", "")
        expected = session.get("csrf_token", "")
        if not expected or not compare_digest(supplied.encode(), expected.encode()):
            return jsonify(error="invalid CSRF token; reload the page and try again"), 403


@app.errorhandler(413)
def too_large(error):
    return jsonify(error="image must be smaller than 10 MB"), 413


@app.get("/")
def index():
    people = list_people(FACES, KNOWN_FACES)
    return render_template("index.html", people=people)


@app.get("/maxibot")
def maxibot():
    return render_template("maxibot.html", robot=ROBOT_HOST)


@app.post("/maxibot/command")
def maxibot_command():
    try:
        reply = requests.get(f"http://{ROBOT_HOST}/command", params={"cmd": request.form.get("cmd", "")}, timeout=5)
    except requests.RequestException:
        return jsonify(error="MaxiBot is not reachable"), 502
    return jsonify(reply=reply.text)


@app.get("/photos/<name>/<filename>")
def photo(name, filename):
    path = (FACES / name / filename).resolve()
    if (not NAME_RE.fullmatch(name) or not path.is_relative_to(FACES.resolve())
            or path.suffix.lower() not in {".jpg", ".jpeg", ".png", ".webp", ".bmp"}
            or not path.is_file()):
        abort(404)
    if request.args.get("thumbnail") == "1":
        response = send_file(io.BytesIO(thumbnail_bytes(str(path), path.stat().st_mtime_ns)), mimetype="image/jpeg")
    else:
        response = send_file(path)
    response.headers["Cache-Control"] = "private, no-store"
    response.headers["X-Content-Type-Options"] = "nosniff"
    return response


@app.post("/recognize")
def recognize():
    img = decode(image_from_request())
    if img is None:
        return jsonify(error="could not decode image"), 400

    results = []
    for face in detect(img):
        vector = embed(img, face)
        match = best_match(vector)
        name, score = match if match else ("unknown", None)
        results.append({
            "name": name,
            "score": score,
            "box": [int(v) for v in face[:4]],
        })

    return jsonify(faces=results, names=[f["name"] for f in results])


@app.post("/enroll")
def enroll():
    # API keys are validated above; browser uploads carry the page's CSRF token.
    name = request.form.get("name", "").strip()
    if not NAME_RE.fullmatch(name):
        return jsonify(error="name must be 1-32 letters, digits, _ or -"), 400

    blob = image_from_request()
    img = decode(blob)
    if img is None:
        return jsonify(error="could not decode image"), 400
    faces = detect(img)
    if len(faces) != 1:
        return jsonify(error=f"found {len(faces)} faces, need exactly 1 to enroll"), 400

    person = FACES / name
    person.mkdir(parents=True, exist_ok=True)
    path = person / f"{uuid4().hex}.jpg"
    feature = embed(img, faces[0])
    if not cv2.imwrite(str(path), img):
        return jsonify(error="could not save image"), 500

    # Append to the live index so the new face matches without a restart.
    KNOWN_FACES.append((name, feature))
    return jsonify(
        saved=str(path.relative_to(FACES.parent)),
        name=name,
        photos=sum(1 for n, _ in KNOWN_FACES if n == name),
    )


if __name__ == "__main__":
    app.run(host="0.0.0.0", port=8040, threaded=False)
