# ============================================================
#  env_secrets.py  —  credentials kept out of the sources (because of git)
#
#  Values are taken from (in this order):
#    1. environment variables    WIFI_SSID=... pio run
#    2. the .env file in the project root (in .gitignore, template .env.example)
#  and passed to the firmware as #define (see include/config.h).
#  Release builds set all of them to "" (scripts/release.sh) → no secrets in the binary.
# ============================================================
Import("env")
import os

KEYS = ("WIFI_SSID", "WIFI_PASSWORD", "WIFI_SSID2", "WIFI_PASSWORD2", "RTP_REMOTE_IP")


def load_dotenv(path):
    vals = {}
    if not os.path.isfile(path):
        return vals
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#") or "=" not in line:
                continue
            key, val = line.split("=", 1)
            key, val = key.strip(), val.strip()
            if len(val) >= 2 and val[0] == val[-1] and val[0] in "\"'":
                val = val[1:-1]
            vals[key] = val
    return vals


dotenv = load_dotenv(os.path.join(env.subst("$PROJECT_DIR"), ".env"))
found = []
for key in KEYS:
    val = os.environ.get(key, dotenv.get(key))
    if val is None:
        continue
    # C string: escape \ and " ; StringifyMacro adds the quotes
    val = val.replace("\\", "\\\\").replace('"', '\\"')
    env.Append(CPPDEFINES=[(key, env.StringifyMacro(val))])
    found.append(key)

if "WIFI_SSID" not in found:
    print("*** env_secrets: WIFI_SSID is not set (.env or environment variable) "
          "- the firmware uses an empty SSID / config.ini on the SD card")
else:
    print("env_secrets: " + ", ".join(found))
