# Familiar — face recognition server

A Python server for MaxiBot (`MaxiBot/`), running on the home computer
**Gecko** and reached on the home LAN at `http://Gecko.local:8040` (web UI and
face recognition) and `ws://Gecko.local:8041` (Gemini voice gateway). It has a
browser interface for managing known faces, a MaxiBot camera and head page, and
a webcam client for recognition and enrollment.
It uses OpenCV YuNet for face detection and SFace for recognition.

## Project layout

- `server/`: recognition API, Gemini gateway, settings, templates, models, and photos.
- `client/`: webcam client and its private `clientsettings.py`.
- `install.sh`: installer entry point; runs `server/install.sh`.
- `.venv-server/`: server environment, kept at the project root for upgrades.

## Install as a service

Use **64-bit Debian or Ubuntu (arm64)** with internet access and a normal user
account that has sudo access. Keep this project in a permanent, user-writable
folder, for example `/home/rada/Projects/desktop-bot`. Paths must not contain spaces or
special characters.

From the project folder, run:

```bash
bash install.sh
```

The installer asks for sudo access for system packages and service setup. It:

- Installs Python and required system libraries.
- Creates `.venv-server/` and installs `server/requirements.txt` (including Gunicorn).
- Downloads missing [YuNet](https://github.com/opencv/opencv_zoo/tree/main/models/face_detection_yunet)
  and [SFace](https://github.com/opencv/opencv_zoo/tree/main/models/face_recognition_sface)
  model files from OpenCV Zoo.
- Generates private credentials in `server/appsettings.py` if it does not exist.
  Existing credentials and face photos are preserved. Empty credentials must be
  filled in before installation can finish.
- Checks application startup, then installs and starts `face-recognition.service`
  and enables it at boot.

Then open `http://Gecko.local:8040` in a browser. The webcam client runs
separately; it is not installed as a service.

`Gecko.local` comes from Avahi (mDNS). With Docker installed, Avahi also
publishes the `docker0` address (172.17.0.1), which the robot cannot reach.
Limit it to the Wi-Fi interface once:

```bash
sudo sed -i 's/^#\?allow-interfaces=.*/allow-interfaces=wlan0/' /etc/avahi/avahi-daemon.conf
sudo systemctl restart avahi-daemon
avahi-resolve -4 -n Gecko.local   # expect 192.168.1.5
```

```bash
sudo systemctl status face-recognition.service
sudo journalctl -u face-recognition.service -f
sudo systemctl restart face-recognition.service
# Stop the service and disable startup at boot:
sudo systemctl disable --now face-recognition.service
```

The service runs as the installing user from this project directory. Do not move
the folder after installation. It uses one synchronous Gunicorn worker because
the OpenCV objects and live recognition index are shared in memory. Do not
increase the worker or thread count without changing that architecture.

After updating the project or dependencies, rerun `bash install.sh`. It preserves
settings and photos and restarts the service. Stop any manually started server
using port 8040 before installing. Package installation requires binary wheels;
if none are available, it stops instead of building OpenCV from source.

## Manual server setup

Create a Python environment and install the server dependencies:

```bash
python3 -m venv .venv
source .venv/bin/activate
pip install -r server/requirements.txt
```

Place these model files in `server/models/` before starting the server:

- `face_detection_yunet_2023mar.onnx`
- `face_recognition_sface_2021dec.onnx`

If you do not already have local settings, copy the example:

```bash
cp server/appsettings.example.py server/appsettings.py
```

Edit `server/appsettings.py` and set the following values:

| Setting | Purpose |
| --- | --- |
| `API_KEY` | Shared client credential for recognition **and enrollment**. |
| `SECRET_KEY` | Private random key for signing browser sessions. |
| `ROBOT_HOST` | MaxiBot address for the `/maxibot` page; defaults to `192.168.1.110`. |

Use separate values for the API key and session key. Generate random
values as needed with:

```bash
python -c "import secrets; print(secrets.token_urlsafe(32))"
```

Start the server:

```bash
python server/server.py
```

Open `http://Gecko.local:8040`. The server listens on all interfaces on port
8040. Restart it after changing settings.

## Browser face library

The browser UI has no login: anyone on the home LAN can open it. Do not expose
ports 8040 and 8041 to the internet. The library page lets you:

- See known people, reference-photo counts, and saved-image thumbnails.
- Click a thumbnail to view a larger image in the right-hand preview panel.
  On narrow screens, the preview appears below the library and upload form.
- Upload a photo containing exactly one face and enter the person's name.
- Reuse a name to add another reference photo for that person.

Names must contain 1–32 letters (Serbian č, ć, š, ž, đ included), digits, underscores, or hyphens. Upload requests
are limited to 10 MB. Newly enrolled faces are available immediately and persist
across restarts.

Photos are grouped by person in a single library:

```text
server/faces/
├── Alex/
│   ├── photo1.jpg
│   └── photo2.jpg
└── Sam/
    └── photo1.jpg
```

All reference photos are compared together; there are no daily or rare groups.
At startup, the server loads usable reference photos into memory. Photos added
manually to these folders require a restart; browser and client uploads update
the recognition index immediately.

## Webcam client

Run the client on a computer with a webcam, graphical desktop, and a terminal.
Use a separate environment from the server: the client needs OpenCV's GUI package,
while the server uses the headless package.

```bash
python3 -m venv .venv-client
source .venv-client/bin/activate
pip install -r client/requirements.txt
```

Copy `client/clientsettings.example.py` to `client/clientsettings.py` beside `client.py`,
then configure the full recognition URL and matching server API key:

```python
SERVER = "http://Gecko.local:8040/recognize"
API_KEY = "your-server-api-key"
```

Start the client:

```bash
python client/client.py
```

| Environment variable | Default | Purpose |
| --- | --- | --- |
| `SERVER` | `clientsettings.SERVER` | Recognition endpoint; enrollment uses `/enroll` on the same server. |
| `API_KEY` | `clientsettings.API_KEY` | Override the configured client key. |
| `CAMERA` | `0` | Webcam device index. |

Environment variables override `client/clientsettings.py` when needed. The client does
not need server `server/appsettings.py`. `client/clientsettings.py`
is ignored by Git to keep your API key private.

### Recognition and enrollment

1. Press **Space** in the live preview to capture and recognize a snapshot.
2. With exactly one detected face, press **E** to enroll it.
3. Enter a name in the terminal; a blank name cancels. No password is needed:
   the API key authorizes enrollment. An existing name adds a reference photo.
4. The client saves the original photo without drawn labels and recognizes the
   snapshot again. A status message reports success or failure; press any key to
   return to the snapshot controls.
5. Press **Space** to resume the live preview, or **Q** / **Escape** to quit.

If multiple people are detected, take another snapshot with just the person you
want to enroll.

## Gemini voice conversations

The separate gateway on port 8041 connects an ESP32 microphone and speaker to
Gemini Live, with optional face-recognition context. See [GEMINI.md](GEMINI.md)
for API-key configuration, installation, the WebSocket protocol, and a smoke test.
The installer also manages `face-conversation.service`. Optional `GEMINI_VOICE`
selects a prebuilt Gemini voice; `GET /voice` lists voices and the current one,
and `POST /voice` with `{"voice": "<name>"}` (or `""` for the default) saves a
choice in `server/voice.json` that overrides it. Both require `X-API-Key`.

Use `GEMINI_MODEL = "gemini-4-live"`: gemini-3.1-flash-live-preview often went
silent after tool calls. gemini-4-live speaks after every tool response, so the
gateway answers all tool calls of one turn together, at the end of the turn.

**Session start (MaxiBot).** The robot turns its head toward the wake word and
stays silent. When the session is ready, the gateway takes frames from
`http://<ROBOT_HOST>/jpg`:

1. If the frame is dark (mean gray level below 60), it turns the IR LEDs on.
2. It centers the head on the largest face, pan and tilt, in up to 3 steps
   (16 px per degree, measured on MaxiBot's camera). The sound direction often
   overshoots and gives no tilt; with no face, the head stays where the sound
   pointed it.
3. It turns the IR LEDs back off.
4. If a face was recognized, Gemini greets with only "Da, <name in the
   vocative>" (for example "Da, Rado"); otherwise the robot plays its chime.

**Remember me.** Say "Zapamti me" ("Remember me"). Gemini asks for your name and
calls the built-in `show_name` tool, which shows it big on the robot screen,
then asks whether it is written correctly. After you confirm, it calls
`remember_face`, which stores the camera frame under that name via `/enroll`
(exactly one face must be in view). Saying it again adds another photo for the
same name, which helps recognition in other light or with glasses.

Built-in tools: `people_present`, `set_language`, `show_name`,
`remember_face`. Command tools in `server/commands/`: `time` (big clock on the
robot for 5 s), `weather` (Novi Sad, Open-Meteo), `light_on` and `light_off`
(the robot's night lamp).

The `ready` message carries a `session` id; `POST /snapshot?session=<id>` with
`X-API-Key` and a raw JPEG body runs face recognition
for that session, like a WebSocket `snapshot`. The result stays on the gateway:
Gemini asks for it with the built-in `people_present` tool only when needed. Asked "who am I?",
it says the recognized name or that it does not know.

Gemini speaks Serbian (Latin script) by default. When the user speaks English
(or back to Serbian) it calls the built-in `set_language` tool; the gateway saves
the last language in `server/language.json` and starts every new conversation in it.

**MaxiBot page:** `/maxibot` shows the robot's MJPEG stream
(`http://<ROBOT_HOST>:81/stream`, loaded by the browser straight from the robot),
its firmware version, pan and tilt sliders with a Center button, an LCD
backlight slider (saved on the robot), and an IR LEDs switch. Commands go
through the server (`POST /maxibot/command`) to the robot's
`GET /command?cmd=...` console.

Each `server/commands/<name>.py` with a `DESCRIPTION` string and a `run()`
function returning text becomes a Gemini tool named `<name>`. When a request
fits the description, Gemini calls it, the gateway runs `run()` (10 s limit), and
Gemini speaks the result. Commands load at startup: restart
`face-conversation.service` after adding one. `commands/time.py` is an example.
`run()` may instead return a dict such as
`{"say": "14:32", "text": "14:32", "seconds": 10}`: Gemini speaks
`say`, and the robot shows `text`. `clock` instead shows big time text (as
`commands/time.py` does). All display fields are optional; the display stays
until the session ends, or exactly `seconds` (up to 600), then the normal screen returns.

## HTTP API

Clients authenticate with the `X-API-Key` header for both endpoints.

| Endpoint | Request | Response |
| --- | --- | --- |
| `POST /recognize` | Raw image bytes, or multipart file field `image` | `faces` containing name, score, and bounding box; plus a `names` list. |
| `POST /enroll` | Multipart fields `image` and `name`; exactly one face required | Saved path, name, and reference-photo count. |

Unrecognized faces have name `unknown` and a null score. Bounding boxes contain
`[x, y, width, height]`. Errors return an `error` message with an HTTP error status.
Browser enrollment instead uses the page's `csrf_token` form field.

## Local files and checks

`.gitignore` excludes Python virtual environments, bytecode caches, the local
`tests/` directory, `server/appsettings.py`, `client/clientsettings.py`, `client_secret*.json`, and downloaded ONNX model weights. Keep
`server/appsettings.example.py` as the shareable configuration template. Reference photos
under `server/faces/` are excluded to keep personal images private.

If the local test directory is present, run checks in the server environment:

```bash
python -m unittest discover -s tests -v
```

The checks require server dependencies and model files. They use synthetic images
and mocked face detections; they do not validate physical webcam interaction or
recognition accuracy. Tests are local and are not included in new Git
checkouts.
