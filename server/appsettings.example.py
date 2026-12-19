"""Copy to appsettings.py and configure locally. Never commit credentials."""
API_KEY = ""
SECRET_KEY = ""
# MaxiBot address for the /maxibot page (camera stream and head commands).
ROBOT_HOST = "192.168.1.110"

# Gemini conversation gateway (port 8041); cloud key stays on the server.
GEMINI_API_KEY = ""
# gemini-3.1-flash-live-preview often went silent after tool calls.
GEMINI_MODEL = "gemini-4-live"
GEMINI_MAX_SESSIONS = 2
# Optional prebuilt voice, e.g. "Kore", "Puck", "Charon"; empty uses Gemini's default.
GEMINI_VOICE = ""
RECOGNIZE_URL = "http://127.0.0.1:8040/recognize"
ENROLL_URL = "http://127.0.0.1:8040/enroll"
# Optional: GEMINI_SYSTEM_INSTRUCTION = "Your assistant instructions..."
