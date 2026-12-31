#!/usr/bin/env python3
"""winvoice: press Ctrl+F12 (the StickS3 front button in USB MIC mode), talk,
press it again; the recording goes to a cloud speech service (Azure Speech or
Groq Whisper) and the text is pasted at the cursor.

Windows 10/11 x64, Python 3.10+, one extra package: `pip install sounddevice`.
No Speech SDK and no Visual C++ runtime: everything is plain HTTPS.

Back ends (config `backend`):
  short  REST API for short audio. Works on the free F0 tier, max 60 s per
         recording, no phrase list.
  fast   Fast transcription API. Needs a paid S0 resource, takes a phrase list
         (vocab.txt) so drug names and abbreviations come out right.
  groq   Groq's Whisper large-v3. Free tier is about 8 audio hours a day; the
         vocabulary goes in as a Whisper prompt. Whisper may answer in
         Simplified Chinese, so install opencc-python-reimplemented and
         winvoice converts the result to Traditional.

Usage:
  py winvoice.py                 run (Ctrl+F12 toggles, Ctrl+Shift+F12 quits)
  py winvoice.py --list-devices  show input devices
  py winvoice.py --test          record 5 s, transcribe, print (no paste)
  py winvoice.py --file a.wav    transcribe a 16 kHz mono WAV, print
"""

from __future__ import annotations

import argparse
import array
import configparser
import datetime
import hashlib
import hmac
import io
import ipaddress
import json
import logging
import logging.handlers
import os
import queue
import socket
import struct
import sys
import threading
import time
import urllib.error
import urllib.request
import uuid
import wave

RATE = 16000
HERE = os.path.dirname(os.path.abspath(__file__))
IS_WINDOWS = os.name == "nt"
log = logging.getLogger("winvoice")


# --------------------------------------------------------------------------
# Config
# --------------------------------------------------------------------------

DEFAULTS = {
    "key": "",
    "region": "",
    "endpoint": "",
    "groq_key": "",
    "groq_model": "whisper-large-v3",
    "groq_url": "https://api.groq.com/openai/v1/audio/transcriptions",
    "opencc": "s2tw",
    "backend": "short",
    "language": "zh-TW",
    "microphone": "StickS3",
    "vocab_file": "vocab.txt",
    "max_seconds": "55",
    "min_seconds": "0.5",
    "silence_peak": "300",
    "output": "paste",
    "restore_clipboard": "true",
    "beep": "true",
    "log_text": "false",
    "timeout": "30",
    "wifi_port": "47100",
    "wifi_allow": "192.168.0.0/16, 100.64.0.0/10",
    "wifi_key": "",
    "day_start_hour": "4",
    "stick_preview": "false",
    "preview_font": "C:/Windows/Fonts/msjh.ttc",
    "stick_notes": "false",
    "notes_file": "",
}


class Config:
    def __init__(self, path: str | None):
        cp = configparser.ConfigParser()
        cp.read_dict({"winvoice": DEFAULTS})
        self.path = path or os.environ.get("WINVOICE_CONFIG") or os.path.join(HERE, "winvoice.ini")
        if os.path.exists(self.path):
            cp.read(self.path, encoding="utf-8-sig")
        s = cp["winvoice"]
        self.key = os.environ.get("AZURE_SPEECH_KEY") or s.get("key").strip()
        self.region = s.get("region").strip()
        self.endpoint = s.get("endpoint").strip().rstrip("/")
        self.groq_key = os.environ.get("GROQ_API_KEY") or s.get("groq_key").strip()
        self.groq_model = s.get("groq_model").strip()
        self.groq_url = s.get("groq_url").strip()
        self.opencc = s.get("opencc").strip()
        self.backend = s.get("backend").strip().lower()
        self.language = s.get("language").strip()
        self.microphone = s.get("microphone").strip()
        vf = s.get("vocab_file").strip()
        self.vocab_file = vf if not vf or os.path.isabs(vf) else os.path.join(HERE, vf)
        self.max_seconds = s.getfloat("max_seconds")
        self.min_seconds = s.getfloat("min_seconds")
        self.silence_peak = s.getint("silence_peak")
        self.output = s.get("output").strip().lower()
        self.restore_clipboard = s.getboolean("restore_clipboard")
        self.beep = s.getboolean("beep")
        self.log_text = s.getboolean("log_text")
        self.timeout = s.getfloat("timeout")
        self.wifi_port = s.getint("wifi_port")
        self.wifi_allow = [ipaddress.ip_network(n.strip(), strict=False)
                           for n in s.get("wifi_allow").split(",") if n.strip()]
        self.wifi_key = s.get("wifi_key").strip()
        self.day_start_hour = max(0, min(s.getint("day_start_hour"), 12))
        self.stick_preview = s.getboolean("stick_preview")
        self.preview_font = s.get("preview_font").strip()
        self.stick_notes = s.getboolean("stick_notes")
        self.notes_file = s.get("notes_file").strip() or os.path.join(os.path.expanduser("~"), "winvoice-notes.md")
        if self.backend == "short":
            # The short-audio API rejects anything over 60 s.
            self.max_seconds = min(self.max_seconds, 58)

    def validate(self) -> list[str]:
        errs = []
        if self.backend not in ("short", "fast", "groq"):
            errs.append("backend must be short, fast or groq")
        elif self.backend == "groq":
            if not self.groq_key:
                errs.append("groq_key is empty (set it in winvoice.ini or GROQ_API_KEY)")
        else:
            if not self.key:
                errs.append("key is empty (set it in winvoice.ini or AZURE_SPEECH_KEY)")
            if not self.region and not self.endpoint:
                errs.append("set region (e.g. eastasia) or endpoint")
        if self.output not in ("paste", "type"):
            errs.append("output must be paste or type")
        return errs


def load_phrases(path: str) -> list[str]:
    if not path or not os.path.exists(path):
        return []
    out = []
    with open(path, encoding="utf-8-sig") as f:
        for line in f:
            line = line.strip()
            if line and not line.startswith("#"):
                out.append(line)
    return out


# --------------------------------------------------------------------------
# Audio helpers
# --------------------------------------------------------------------------

def pcm_to_wav(pcm: bytes, rate: int = RATE) -> bytes:
    buf = io.BytesIO()
    with wave.open(buf, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(pcm)
    return buf.getvalue()


def pcm_peak(pcm: bytes) -> int:
    a = array.array("h")
    a.frombytes(pcm[: len(pcm) - len(pcm) % 2])
    if sys.byteorder != "little":
        a.byteswap()
    return max((abs(x) for x in a), default=0)


def find_input_device(name: str):
    """Index of the first input device whose name contains `name`, or None
    (= system default). MME devices come first in sounddevice's list and
    resample to 16 kHz for us, so the first match is the one we want."""
    import sounddevice as sd
    inputs = [(i, d) for i, d in enumerate(sd.query_devices()) if d["max_input_channels"] > 0]
    if not inputs:
        log.error("Windows reports no microphone at all (run --list-devices for what to check)")
        return None
    if not name:
        return None
    for i, d in inputs:
        if name.lower() in d["name"].lower():
            return i
    log.warning("no input device matches %r, using the default microphone", name)
    return None


NO_MIC_HELP = """Windows reports no microphone at all. Check:
  1. The stick is plugged in with a data cable (a charge-only cable shows no device)
     and is on the USB MIC screen; Windows should chime when it connects.
  2. Settings > System > Sound > Input lists "StickS3-Mic"; if not, look in
     Device Manager under "Audio inputs and outputs" and "Sound, video and game controllers".
  3. Settings > Privacy > Microphone: "Allow apps to access your microphone" and
     "Allow desktop apps to access your microphone" are On.
  4. Control Panel > Sound > Recording: right-click, "Show Disabled Devices",
     enable StickS3-Mic and "Set as Default Device".
Then run: py winvoice.py --list-devices"""


class Recorder:
    def __init__(self, device):
        self.device = device
        self.stream = None
        self.buf = bytearray()
        self.lock = threading.Lock()

    def _cb(self, data, frames, t, status):
        with self.lock:
            self.buf.extend(data)

    def start(self):
        import sounddevice as sd
        self.buf = bytearray()
        self.stream = sd.RawInputStream(samplerate=RATE, channels=1, dtype="int16",
                                        device=self.device, callback=self._cb)
        self.stream.start()

    def stop(self) -> bytes:
        if self.stream is not None:
            try:
                self.stream.stop()
                self.stream.close()
            finally:
                self.stream = None
        with self.lock:
            return bytes(self.buf)


# --------------------------------------------------------------------------
# Azure
# --------------------------------------------------------------------------

class TranscribeError(Exception):
    pass


def _http(req: urllib.request.Request, timeout: float) -> dict:
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            return json.loads(r.read().decode("utf-8"))
    except urllib.error.HTTPError as e:
        body = e.read().decode("utf-8", "replace")[:300]
        raise TranscribeError(f"HTTP {e.code}: {body}") from None
    except (urllib.error.URLError, TimeoutError, OSError) as e:
        raise TranscribeError(f"network: {e}") from None


def short_url(cfg: Config) -> str:
    if cfg.region:
        base = f"https://{cfg.region}.stt.speech.microsoft.com"
    else:
        base = cfg.endpoint + "/stt"
    return (base + "/speech/recognition/conversation/cognitiveservices/v1"
            f"?language={cfg.language}&format=simple&profanity=raw")


def fast_url(cfg: Config) -> str:
    base = cfg.endpoint or f"https://{cfg.region}.api.cognitive.microsoft.com"
    return base + "/speechtotext/transcriptions:transcribe?api-version=2025-10-15"


def transcribe_short(wav: bytes, cfg: Config) -> str:
    req = urllib.request.Request(short_url(cfg), data=wav, method="POST", headers={
        "Ocp-Apim-Subscription-Key": cfg.key,
        "Content-Type": "audio/wav; codecs=audio/pcm; samplerate=16000",
        "Accept": "application/json",
    })
    j = _http(req, cfg.timeout)
    status = j.get("RecognitionStatus")
    if status == "Success":
        return (j.get("DisplayText") or "").strip()
    if status in ("NoMatch", "InitialSilenceTimeout", "BabbleTimeout"):
        return ""
    raise TranscribeError(f"RecognitionStatus={status}")


def multipart(fields: list[tuple[str, str]], file_field: str, wav: bytes) -> tuple[bytes, str]:
    boundary = "----winvoice" + uuid.uuid4().hex
    parts = []
    for name, value in fields:
        parts.append(f'--{boundary}\r\nContent-Disposition: form-data; name="{name}"\r\n\r\n'.encode())
        parts.append(value.encode("utf-8") + b"\r\n")
    parts.append(f'--{boundary}\r\nContent-Disposition: form-data; name="{file_field}"; '
                 'filename="audio.wav"\r\nContent-Type: audio/wav\r\n\r\n'.encode())
    parts.append(wav)
    parts.append(f"\r\n--{boundary}--\r\n".encode())
    return b"".join(parts), f"multipart/form-data; boundary={boundary}"


def fast_body(wav: bytes, cfg: Config, phrases: list[str]) -> tuple[bytes, str]:
    definition: dict = {"locales": [cfg.language], "profanityFilterMode": "None"}
    if phrases:
        definition["phraseList"] = {"phrases": phrases}
    return multipart([("definition", json.dumps(definition, ensure_ascii=False))], "audio", wav)


def transcribe_fast(wav: bytes, cfg: Config, phrases: list[str]) -> str:
    body, ctype = fast_body(wav, cfg, phrases)
    req = urllib.request.Request(fast_url(cfg), data=body, method="POST", headers={
        "Ocp-Apim-Subscription-Key": cfg.key,
        "Content-Type": ctype,
        "Accept": "application/json",
    })
    j = _http(req, cfg.timeout)
    texts = [p.get("text", "") for p in j.get("combinedPhrases", [])]
    return "".join(t.strip() for t in texts).strip()


def whisper_prompt(phrases: list[str]) -> str:
    """Whisper continues in the style of its prompt, so a Traditional Chinese
    sentence nudges it away from Simplified output. The vocabulary is joined
    into one sentence, as btmic does; Whisper only reads ~224 tokens of it."""
    prompt = "以下是繁體中文的口述內容。"
    if phrases:
        prompt += "，".join(phrases) + "。"
    return prompt[:150]


def whisper_language(language: str) -> str:
    # Whisper wants ISO-639-1: zh-TW -> zh
    return language.split("-")[0].lower()


def transcribe_groq(wav: bytes, cfg: Config, phrases: list[str]) -> str:
    body, ctype = multipart([
        ("model", cfg.groq_model),
        ("language", whisper_language(cfg.language)),
        ("prompt", whisper_prompt(phrases)),
        ("response_format", "json"),
        ("temperature", "0"),
    ], "file", wav)
    req = urllib.request.Request(cfg.groq_url, data=body, method="POST", headers={
        "Authorization": f"Bearer {cfg.groq_key}",
        "Content-Type": ctype,
        "Accept": "application/json",
        # Groq sits behind Cloudflare, which may refuse urllib's default agent.
        "User-Agent": "winvoice/1.0",
    })
    j = _http(req, cfg.timeout)
    return (j.get("text") or "").strip()


# What Whisper says over silence or noise: subtitle credits from its training data.
WHISPER_JUNK = ("字幕由", "Amara", "點贊", "点赞", "請訂閱", "请订阅", "訂閱我", "订阅我",
                "謝謝觀看", "谢谢观看", "感謝觀看", "感谢观看", "感謝收看", "感谢收看",
                "明鏡與點點", "明镜与点点")


def drop_whisper_junk(text: str) -> str:
    if len(text) <= 40 and any(j in text for j in WHISPER_JUNK):
        log.info("dropped a likely Whisper hallucination (%d chars)", len(text))
        return ""
    return text


_converter = None


def to_traditional(text: str, mode: str) -> str:
    """Simplified -> Traditional with OpenCC (pip install
    opencc-python-reimplemented). s2tw only swaps characters to Taiwan's
    standard forms; s2twp also rewrites vocabulary (软件 -> 軟體)."""
    global _converter
    if not mode or not text:
        return text
    if _converter is None:
        try:
            from opencc import OpenCC
            _converter = OpenCC(mode)
        except Exception as e:  # not installed, or unknown mode
            log.warning("OpenCC unavailable (%s); output is not converted", e)
            _converter = False
    return _converter.convert(text) if _converter else text


def transcribe(wav: bytes, cfg: Config, phrases: list[str]) -> str:
    if cfg.backend == "fast":
        return transcribe_fast(wav, cfg, phrases)
    if cfg.backend == "groq":
        # Azure already answers in zh-TW; only Whisper needs the conversion.
        return to_traditional(drop_whisper_junk(transcribe_groq(wav, cfg, phrases)), cfg.opencc)
    return transcribe_short(wav, cfg)


# --------------------------------------------------------------------------
# Wi-Fi: recordings from the stick's WIFI app over Tailscale (docs/WIFI-PLAN.md)
#
# The stick connects to us. stick -> PC: u16 length + one docs/BT-MIC.md frame;
# PC -> stick: b"C" + status + session (u16), status 1 BUSY, 2 DONE, 3 ERR, 5 PING.
# --------------------------------------------------------------------------

ADPCM_STEP = (
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230,
    253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963,
    1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327,
    3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487,
    12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767)
ADPCM_INDEX = (-1, -1, -1, -1, 2, 4, 6, 8) * 2

FRAME_AUDIO, FRAME_END, FRAME_START = 1, 2, 3
CTRL_BUSY, CTRL_DONE, CTRL_ERR, CTRL_PING, CTRL_RETRY = 1, 2, 3, 5, 6
FLAG_OFFLINE = 0x01   # frame byte 7: a note stored on the stick, to be filed and never pasted
PEER_STORES = 0x0001  # in the session field of a PING: "I file stored notes" (older sticks ignore it)

# What the stick is told after a take (docs/BT-MIC.md v1.4, main/stick_msg.h). It announces what it
# understands in byte 11 of every frame (caps); an old stick sends 0 and only ever gets the CTRL status.
CAPS_RESULT, CAPS_LINE = 0x01, 0x02
OUT_KEPT, OUT_SILENT, OUT_FAILED, OUT_EMPTY, OUT_NOT_PASTED = 1, 2, 3, 4, 5


def find_reply(query: bytes, psk: bytes, port: int) -> bytes | None:
    """The answer to a stick that broadcasts "which computer knows my pairing key?" (main/setup_util.h)."""
    if len(query) != 21 or query[:5] != b"OMSQ1":
        return None
    p = struct.pack("<H", port)
    return b"OMSR1" + p + _wifi_mac(psk, b"D", query[5:], p)


def control_record(status: int, session: int) -> bytes:
    return b"C" + bytes([status, session & 0xFF, (session >> 8) & 0xFF])


def result_record(outcome: int, session: int, count: int) -> bytes:
    """'R', outcome, session, count: always 6 bytes (older firmware reads at most 8)."""
    return struct.pack("<BBHH", 0x52, outcome, session & 0xFFFF, max(0, min(count, 999)))


def line_record(session: int, w: int, h: int, bits: bytes) -> bytes | None:
    """'L', session, w, h, flags = 0, then h rows of w/8 bytes (leftmost pixel = top bit); None if it breaks the rules."""
    if not (8 <= w <= 128 and w % 8 == 0 and 1 <= h <= 32 and len(bits) == w // 8 * h):
        return None
    return struct.pack("<BHBBB", 0x4C, session & 0xFFFF, w, h, 0) + bits


def reply_records(caps: int, outcome: int | None, session: int, count: int,
                  line: bytes | None, legacy: int | None) -> list[bytes]:
    """In wire order: 'R', 'L' (only for a written or unpasted take), then the old-style status."""
    out: list[bytes] = []
    if caps & CAPS_RESULT and outcome is not None:
        out.append(result_record(outcome, session, count))
        if caps & CAPS_LINE and line and outcome in (OUT_KEPT, OUT_NOT_PASTED):
            out.append(line)
    if legacy is not None:
        out.append(control_record(legacy, session))
    return out


class DayCounter:
    """Takes written down today. The day starts at start_hour (default 4 am) so a night shift stays one day.
    Only a date and a number are stored, never any text."""

    def __init__(self, path: str | None = None, start_hour: int = 4, now=None):
        if path is None:
            base = os.environ.get("LOCALAPPDATA")
            path = (os.path.join(base, "winvoice", "count.json") if base
                    else os.path.join(os.path.expanduser("~"), ".winvoice-count.json"))
        self.path, self.start_hour = path, start_hour
        self.now = now or datetime.datetime.now
        self._lock = threading.Lock()

    def _today(self) -> str:
        return (self.now() - datetime.timedelta(hours=self.start_hour)).strftime("%Y-%m-%d")

    def current(self) -> int:
        try:
            with open(self.path, encoding="utf-8") as f:
                d = json.load(f)
            if d.get("day") == self._today() and isinstance(d.get("n"), int) and d["n"] >= 0:
                return d["n"]
        except (OSError, ValueError, AttributeError):
            pass  # missing or damaged file: start again from 0
        return 0

    def bump(self) -> int:
        with self._lock:
            n = self.current() + 1
            try:
                os.makedirs(os.path.dirname(self.path) or ".", exist_ok=True)
                tmp = self.path + ".tmp"
                with open(tmp, "w", encoding="utf-8") as f:
                    json.dump({"day": self._today(), "n": n}, f)
                os.replace(tmp, self.path)
            except OSError as e:
                log.warning("cannot write the day count: %s", e)
            return n


def render_line(text: str, font_path: str) -> bytes | None:
    """First line of the text as a 128 x 16 one-bit picture for the stick's 'L' record (256 bytes).
    Optional: needs Pillow (py -m pip install pillow) and a CJK font; drawn in memory, never saved."""
    try:
        from PIL import Image, ImageDraw, ImageFont
        font = ImageFont.truetype(font_path, 13)
    except Exception as e:  # no Pillow or no such font: the stick simply shows no text line
        log.warning("stick_preview is on but the picture cannot be drawn: %s", e)
        return None
    first = next((ln.strip() for ln in text.splitlines() if ln.strip()), "")
    if not first:
        return None
    img = Image.new("1", (128, 16), 0)
    draw = ImageDraw.Draw(img)
    while len(first) > 1 and draw.textlength(first, font=font) > 128:
        first = first[:-1]
    draw.text((0, 1), first, font=font, fill=1)
    return img.tobytes()  # rows top to bottom, 16 bytes each, leftmost pixel in the top bit


def adpcm_decode(data: bytes, pred: int, idx: int) -> bytes:
    """IMA ADPCM, low nibble first, as main/btmic.c encodes it."""
    out = array.array("h")
    for byte in data:
        for code in (byte & 0x0F, byte >> 4):
            step = ADPCM_STEP[idx]
            diff = step >> 3
            if code & 4:
                diff += step
            if code & 2:
                diff += step >> 1
            if code & 1:
                diff += step >> 2
            pred = pred - diff if code & 8 else pred + diff
            pred = max(-32768, min(32767, pred))
            idx = max(0, min(88, idx + ADPCM_INDEX[code]))
            out.append(pred)
    if sys.byteorder != "little":
        out.byteswap()
    return out.tobytes()


WIFI_KEY_MIN = 12


def _wifi_mac(psk: bytes, tag: bytes, x: bytes, y: bytes) -> bytes:
    return hmac.new(psk, tag + x + y, hashlib.sha256).digest()


def _recv_exact(conn: socket.socket, n: int) -> bytes | None:
    buf = b""
    while len(buf) < n:
        chunk = conn.recv(n - len(buf))
        if not chunk:
            return None
        buf += chunk
    return buf


class StickServer:
    """Accepts the stick's TCP connection. For each finished recording it calls
    on_recording(pcm, reply, stats); reply(status) sends BUSY/DONE/ERR back."""

    def __init__(self, cfg: Config, on_recording):
        self.cfg = cfg
        self.on_recording = on_recording

    def start(self) -> None:
        if len(self.cfg.wifi_key.encode()) < WIFI_KEY_MIN:
            raise ValueError(f"wifi_key in winvoice.ini must be at least {WIFI_KEY_MIN} characters "
                             "(make one with: py -c \"import secrets;print(secrets.token_hex(10))\")")
        try:
            import cryptography  # noqa: F401
        except ImportError:
            raise ValueError("the network receiver needs the 'cryptography' package: "
                             "py -m pip install cryptography") from None
        srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        srv.bind(("0.0.0.0", self.cfg.wifi_port))
        srv.listen(2)
        log.info("waiting for the stick on TCP port %d", self.cfg.wifi_port)
        threading.Thread(target=self._accept, args=(srv,), daemon=True).start()
        try:  # lets the stick find this PC without anybody typing an address
            udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            udp.bind(("0.0.0.0", self.cfg.wifi_port))
            threading.Thread(target=self._answer_finders, args=(udp,), daemon=True).start()
        except OSError as e:
            log.warning("cannot answer the stick's search on UDP port %d: %s", self.cfg.wifi_port, e)

    def _answer_finders(self, udp: socket.socket) -> None:
        while True:
            try:
                query, addr = udp.recvfrom(64)
                answer = find_reply(query, self.cfg.wifi_key.encode(), self.cfg.wifi_port)
                if answer and self._allowed(addr[0]):
                    udp.sendto(answer, addr)
            except OSError:  # Windows reports an unreachable earlier receiver here
                time.sleep(0.1)

    def _allowed(self, ip: str) -> bool:
        addr = ipaddress.ip_address(ip)
        return addr.is_loopback or any(addr in n for n in self.cfg.wifi_allow)

    def _accept(self, srv: socket.socket) -> None:
        while True:
            conn, (ip, port) = srv.accept()
            if not self._allowed(ip):
                log.warning("refused a connection from %s (not in wifi_allow)", ip)
                conn.close()
                continue
            log.info("stick connected from %s", ip)
            threading.Thread(target=self._serve, args=(conn, ip), daemon=True).start()

    def _handshake(self, conn: socket.socket):
        """Mutual proof that both ends know wifi_key, then one key per direction.
        stick -> PC: ns (16 random bytes)
        PC -> stick: np (16 random) + HMAC(key, 'P' ns np)
        stick -> PC: HMAC(key, 'S' np ns)
        Returns (key stick->PC, key PC->stick), or None when the stick fails the check."""
        psk = self.cfg.wifi_key.encode()
        conn.settimeout(5)
        ns = _recv_exact(conn, 16)
        if ns is None:
            return None
        np_ = os.urandom(16)
        conn.sendall(np_ + _wifi_mac(psk, b"P", ns, np_))
        got = _recv_exact(conn, 32)
        if got is None or not hmac.compare_digest(got, _wifi_mac(psk, b"S", np_, ns)):
            return None
        return _wifi_mac(psk, b"1", ns, np_), _wifi_mac(psk, b"2", ns, np_)

    def _serve(self, conn: socket.socket, ip: str) -> None:
        from cryptography.exceptions import InvalidTag
        from cryptography.hazmat.primitives.ciphers.aead import AESGCM
        try:
            keys = self._handshake(conn)
        except OSError as e:
            log.info("handshake with %s failed: %s", ip, e)
            keys = None
        if keys is None:
            log.warning("refused %s: it did not prove it knows wifi_key (wrong key on the stick?)", ip)
            conn.close()
            return
        log.info("stick at %s passed the pairing-key check", ip)
        rx, tx = AESGCM(keys[0]), AESGCM(keys[1])
        rx_n = 0
        tx_n = 0
        lock = threading.Lock()
        alive = threading.Event()
        alive.set()

        def send_records(records: list[bytes]) -> None:
            nonlocal tx_n
            try:
                with lock:  # counting the nonce and writing stay together: wire order = counter order
                    for msg in records:
                        hdr = struct.pack("<H", len(msg) + 16)
                        conn.sendall(hdr + tx.encrypt(struct.pack("<QI", tx_n, 0), msg, hdr))
                        tx_n += 1
            except OSError:
                alive.clear()

        def send_ctrl(status: int, session: int) -> None:
            send_records([control_record(status, session)])

        def pinger() -> None:
            while alive.is_set():
                send_ctrl(CTRL_PING, PEER_STORES if self.cfg.stick_notes else 0)
                time.sleep(2)

        threading.Thread(target=pinger, daemon=True).start()
        session, pcm, expect, lost, t_start = None, bytearray(), 0, 0, 0.0
        caps = 0
        stored = False
        try:
            conn.settimeout(30)  # the stick only talks while recording; pings keep TCP alive
            while alive.is_set():
                try:
                    head = _recv_exact(conn, 2)
                except socket.timeout:
                    continue
                if head is None:
                    break
                n = head[0] | head[1] << 8
                if n < 16 + 12 or n > 16 + 12 + 160 + 8:   # nothing the stick sends is outside this
                    log.warning("bad record length %d from %s", n, ip)
                    break
                body = _recv_exact(conn, n)
                if body is None:
                    break
                try:
                    frame = rx.decrypt(struct.pack("<QI", rx_n, 0), body, head)
                except InvalidTag:
                    log.warning("record from %s failed authentication; closing", ip)
                    break
                rx_n += 1
                if len(frame) < 12:
                    break
                ver, ftype, sess, seq, codec, flags, pred, idx = struct.unpack_from("<BBHHBBhB", frame)
                if frame[11]:
                    caps = frame[11]
                if ftype == FRAME_START:
                    session, pcm, expect, lost, t_start = sess, bytearray(), 1, 0, time.monotonic()
                    stored = bool(flags & FLAG_OFFLINE)
                elif ftype == FRAME_AUDIO and sess == session:
                    if seq > expect:  # TCP should never lose frames; keep the timing if it does
                        lost += seq - expect
                        pcm += b"\0\0" * 320 * (seq - expect)
                    pcm += adpcm_decode(frame[12:], pred, idx)
                    expect = seq + 1
                elif ftype == FRAME_END and sess == session:
                    stats = {"session": session, "frames": expect - 1, "lost": lost, "ip": ip,
                             "seconds": len(pcm) / 2 / RATE, "wall": time.monotonic() - t_start}
                    send_ctrl(CTRL_BUSY, session)

                    def reply(legacy: int | None, outcome: int | None = None, count: int = 0,
                              line: bytes | None = None, s_: int = session, c_: int = caps) -> None:
                        send_records(reply_records(c_, outcome, s_, count, line, legacy))

                    stats["caps"] = caps
                    stats["stored"] = stored
                    self.on_recording(bytes(pcm), reply, stats)
                    session = None
        except OSError as e:
            log.info("stick connection error: %s", e)
        finally:
            alive.clear()
            conn.close()
            log.info("stick disconnected (%s)", ip)


# --------------------------------------------------------------------------
# Windows: hotkey, clipboard, keystrokes, beeps
# --------------------------------------------------------------------------

if IS_WINDOWS:
    import ctypes
    from ctypes import wintypes

    user32 = ctypes.WinDLL("user32", use_last_error=True)
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)

    ULONG_PTR = ctypes.c_size_t

    class KEYBDINPUT(ctypes.Structure):
        _fields_ = [("wVk", wintypes.WORD), ("wScan", wintypes.WORD), ("dwFlags", wintypes.DWORD),
                    ("time", wintypes.DWORD), ("dwExtraInfo", ULONG_PTR)]

    class MOUSEINPUT(ctypes.Structure):
        _fields_ = [("dx", wintypes.LONG), ("dy", wintypes.LONG), ("mouseData", wintypes.DWORD),
                    ("dwFlags", wintypes.DWORD), ("time", wintypes.DWORD), ("dwExtraInfo", ULONG_PTR)]

    class HARDWAREINPUT(ctypes.Structure):
        _fields_ = [("uMsg", wintypes.DWORD), ("wParamL", wintypes.WORD), ("wParamH", wintypes.WORD)]

    class _INPUTUNION(ctypes.Union):
        _fields_ = [("ki", KEYBDINPUT), ("mi", MOUSEINPUT), ("hi", HARDWAREINPUT)]

    class INPUT(ctypes.Structure):
        _fields_ = [("type", wintypes.DWORD), ("u", _INPUTUNION)]

    user32.SendInput.argtypes = [wintypes.UINT, ctypes.POINTER(INPUT), ctypes.c_int]
    user32.SendInput.restype = wintypes.UINT
    user32.RegisterHotKey.argtypes = [wintypes.HWND, ctypes.c_int, wintypes.UINT, wintypes.UINT]
    user32.RegisterHotKey.restype = wintypes.BOOL
    user32.GetMessageW.argtypes = [ctypes.POINTER(wintypes.MSG), wintypes.HWND, wintypes.UINT, wintypes.UINT]
    user32.GetMessageW.restype = wintypes.BOOL
    user32.PostThreadMessageW.argtypes = [wintypes.DWORD, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
    user32.OpenClipboard.argtypes = [wintypes.HWND]
    user32.OpenClipboard.restype = wintypes.BOOL
    user32.CloseClipboard.restype = wintypes.BOOL
    user32.EmptyClipboard.restype = wintypes.BOOL
    user32.GetClipboardData.argtypes = [wintypes.UINT]
    user32.GetClipboardData.restype = wintypes.HANDLE
    user32.SetClipboardData.argtypes = [wintypes.UINT, wintypes.HANDLE]
    user32.SetClipboardData.restype = wintypes.HANDLE
    user32.GetAsyncKeyState.argtypes = [ctypes.c_int]
    user32.GetAsyncKeyState.restype = ctypes.c_short
    user32.RegisterClipboardFormatW.argtypes = [wintypes.LPCWSTR]
    user32.RegisterClipboardFormatW.restype = wintypes.UINT
    kernel32.GlobalAlloc.argtypes = [wintypes.UINT, ctypes.c_size_t]
    kernel32.GlobalAlloc.restype = wintypes.HGLOBAL
    kernel32.GlobalLock.argtypes = [wintypes.HGLOBAL]
    kernel32.GlobalLock.restype = wintypes.LPVOID
    kernel32.GlobalUnlock.argtypes = [wintypes.HGLOBAL]
    kernel32.GlobalFree.argtypes = [wintypes.HGLOBAL]
    kernel32.GlobalFree.restype = wintypes.HGLOBAL
    kernel32.CreateMutexW.argtypes = [wintypes.LPVOID, wintypes.BOOL, wintypes.LPCWSTR]
    kernel32.CreateMutexW.restype = wintypes.HANDLE
    kernel32.GetCurrentThreadId.restype = wintypes.DWORD

    INPUT_KEYBOARD = 1
    KEYEVENTF_KEYUP = 0x0002
    KEYEVENTF_UNICODE = 0x0004
    VK_CONTROL, VK_SHIFT, VK_MENU, VK_LWIN, VK_RWIN = 0x11, 0x10, 0x12, 0x5B, 0x5C
    VK_F12, VK_V = 0x7B, 0x56
    MOD_ALT, MOD_CONTROL, MOD_SHIFT, MOD_NOREPEAT = 0x1, 0x2, 0x4, 0x4000
    WM_HOTKEY, WM_APP = 0x0312, 0x8000
    CF_UNICODETEXT, GMEM_MOVEABLE = 13, 0x0002
    ERROR_ALREADY_EXISTS = 183

    def _key(vk=0, scan=0, flags=0) -> INPUT:
        inp = INPUT(type=INPUT_KEYBOARD)
        inp.u.ki = KEYBDINPUT(wVk=vk, wScan=scan, dwFlags=flags, time=0, dwExtraInfo=0)
        return inp

    def _send(inputs: list) -> bool:
        arr = (INPUT * len(inputs))(*inputs)
        if user32.SendInput(len(inputs), arr, ctypes.sizeof(INPUT)) != len(inputs):
            log.warning("SendInput was blocked (err %d)", ctypes.get_last_error())
            return False
        return True

    user32.GetForegroundWindow.argtypes = []
    user32.GetForegroundWindow.restype = ctypes.c_void_p

    def has_foreground_window() -> bool:
        """Without a window that has the focus (cursor on the bare desktop) a paste goes nowhere."""
        return bool(user32.GetForegroundWindow())

    def wait_modifiers_released(limit: float = 1.5) -> None:
        """The hotkey itself includes Ctrl; a held modifier would turn our
        Ctrl+V or typed text into some other shortcut."""
        end = time.monotonic() + limit
        while time.monotonic() < end:
            if not any(user32.GetAsyncKeyState(vk) & 0x8000
                       for vk in (VK_CONTROL, VK_SHIFT, VK_MENU, VK_LWIN, VK_RWIN)):
                return
            time.sleep(0.02)

    def _open_clipboard() -> bool:
        for _ in range(20):
            if user32.OpenClipboard(None):
                return True
            time.sleep(0.025)
        return False

    def get_clipboard_text() -> str | None:
        if not _open_clipboard():
            return None
        try:
            h = user32.GetClipboardData(CF_UNICODETEXT)
            if not h:
                return None
            p = kernel32.GlobalLock(h)
            if not p:
                return None
            try:
                return ctypes.wstring_at(p)
            finally:
                kernel32.GlobalUnlock(h)
        finally:
            user32.CloseClipboard()

    def _alloc(data: bytes):
        h = kernel32.GlobalAlloc(GMEM_MOVEABLE, len(data))
        if not h:
            return None
        p = kernel32.GlobalLock(h)
        ctypes.memmove(p, data, len(data))
        kernel32.GlobalUnlock(h)
        return h

    def _mark_private() -> None:
        """Tell Windows this clipboard content is not for the clipboard history
        (Win+V) or the cloud clipboard, so dictated text stays out of both.
        Called with the clipboard open."""
        for name, value in (("ExcludeClipboardContentFromMonitorProcessing", 0),
                            ("CanIncludeInClipboardHistory", 0),
                            ("CanUploadToCloudClipboard", 0)):
            fmt = user32.RegisterClipboardFormatW(name)
            h = _alloc(value.to_bytes(4, "little")) if fmt else None
            if h and not user32.SetClipboardData(fmt, h):
                kernel32.GlobalFree(h)

    def set_clipboard_text(text: str, private: bool = False) -> bool:
        h = _alloc(text.encode("utf-16-le") + b"\x00\x00")
        if not h:
            return False
        if not _open_clipboard():
            kernel32.GlobalFree(h)
            return False
        try:
            user32.EmptyClipboard()
            if not user32.SetClipboardData(CF_UNICODETEXT, h):
                kernel32.GlobalFree(h)
                return False
            if private:
                _mark_private()
            return True  # the clipboard owns h now
        finally:
            user32.CloseClipboard()

    def paste_text(text: str, restore: bool) -> bool:
        """True when the paste keystrokes went out. False: the text stays on the clipboard for Ctrl+V."""
        old = get_clipboard_text() if restore else None
        if not set_clipboard_text(text, private=True):
            log.warning("clipboard busy, typing instead")
            return type_text(text)
        if not has_foreground_window():
            log.warning("no window has the focus: the text is on the clipboard, not pasted")
            return False
        wait_modifiers_released()
        if not _send([_key(VK_CONTROL), _key(VK_V), _key(VK_V, flags=KEYEVENTF_KEYUP),
                      _key(VK_CONTROL, flags=KEYEVENTF_KEYUP)]):
            return False                      # blocked: leave the text on the clipboard instead of overwriting it
        if old is not None:
            # Give the target app time to read the clipboard before we put the
            # old text back. Only text survives; an image on the clipboard is lost.
            time.sleep(0.6)
            set_clipboard_text(old)
        return True

    def type_text(text: str) -> bool:
        if not has_foreground_window():
            log.warning("no window has the focus: nothing typed")
            return False
        wait_modifiers_released()
        units = text.encode("utf-16-le")
        inputs = []
        for i in range(0, len(units), 2):
            cu = int.from_bytes(units[i:i + 2], "little")
            inputs.append(_key(scan=cu, flags=KEYEVENTF_UNICODE))
            inputs.append(_key(scan=cu, flags=KEYEVENTF_UNICODE | KEYEVENTF_KEYUP))
        ok = True
        for i in range(0, len(inputs), 200):
            ok = _send(inputs[i:i + 200]) and ok
        return ok

    def _beep(pattern) -> None:
        import winsound
        for f, d in pattern:
            winsound.Beep(f, d)

    def beep(kind: str) -> None:
        pattern = {"start": [(880, 90)], "stop": [(587, 90)],
                   "error": [(300, 160), (300, 160)], "ready": [(660, 60), (880, 60)]}[kind]
        threading.Thread(target=_beep, args=(pattern,), daemon=True).start()


# --------------------------------------------------------------------------
# App
# --------------------------------------------------------------------------

HOTKEY_TOGGLE, HOTKEY_QUIT = 1, 2
MSG_TOGGLE = 0x8000 + 1  # WM_APP + 1, posted by the max-length timer


def save_note(path: str, text: str) -> None:
    with open(path, "a", encoding="utf-8") as f:
        f.write(f"## {datetime.datetime.now():%Y-%m-%d %H:%M}\n\n{text}\n\n")
        f.flush()
        os.fsync(f.fileno())


class App:
    def __init__(self, cfg: Config):
        self.cfg = cfg
        self.recorder = Recorder(find_input_device(cfg.microphone))
        self.recording = False
        self.timer: threading.Timer | None = None
        self.jobs: queue.Queue = queue.Queue()
        self.main_thread_id = 0
        self.generation = 0  # tells a stale max-length timer from the current one
        self.counter = DayCounter(start_hour=cfg.day_start_hour)
        threading.Thread(target=self._worker, daemon=True).start()

    def notify(self, kind: str) -> None:
        if self.cfg.beep:
            beep(kind)

    def toggle(self) -> None:
        if not self.recording:
            try:
                self.recorder.start()
            except Exception as e:  # device unplugged, in use, ...
                log.error("cannot open microphone: %s", e)
                self.notify("error")
                return
            self.recording = True
            self.generation += 1
            self.notify("start")
            self.timer = threading.Timer(self.cfg.max_seconds, self._timeout, args=(self.generation,))
            self.timer.daemon = True
            self.timer.start()
            log.info("recording")
        else:
            if self.timer:
                self.timer.cancel()
                self.timer = None
            pcm = self.recorder.stop()
            self.recording = False
            self.notify("stop")
            self.jobs.put((pcm, None, False))

    def _timeout(self, generation: int) -> None:
        # Hand the stop to the main thread so toggle() only ever runs there.
        log.info("max length reached, stopping")
        user32.PostThreadMessageW(self.main_thread_id, MSG_TOGGLE, generation, 0)

    def _worker(self) -> None:
        while True:
            pcm, reply, stored = self.jobs.get()
            if stored:
                self._file_note(pcm, reply)
                continue
            outcome, line = OUT_FAILED, None
            try:
                outcome, line = self._process(pcm, want_line=bool(reply) and self.cfg.stick_preview)
            except Exception:
                log.exception("unexpected error")
                self.notify("error")
            if reply:  # only takes from the stick are counted and answered
                count = self.counter.current()
                if outcome == OUT_KEPT:
                    count = self.counter.bump()
                log.info("result %d, %d today", outcome, count)
                # an unpasted take stays "delivered" for old sticks (DONE); the new ones read the result
                reply(CTRL_DONE if outcome in (OUT_KEPT, OUT_NOT_PASTED) else CTRL_ERR, outcome, count, line)

    def on_stick_recording(self, pcm: bytes, reply, stats: dict) -> None:
        log.info("stick: %.1f s audio, %d frames, %d lost", stats["seconds"], stats["frames"], stats["lost"])
        self.jobs.put((pcm, reply, stats.get("stored", False)))

    def _file_note(self, pcm: bytes, reply) -> None:
        """A note recorded earlier: the cursor is somewhere else by now, so it goes into notes_file.
        The stick deletes its copy only on DONE, so DONE is sent once the text is safely in the file."""
        try:
            if not self.cfg.stick_notes:
                reply(CTRL_RETRY)
                return
            secs = len(pcm) / 2 / RATE
            text = ""
            if secs >= self.cfg.min_seconds and pcm_peak(pcm) >= self.cfg.silence_peak:
                text = transcribe(pcm_to_wav(pcm), self.cfg, load_phrases(self.cfg.vocab_file))
            if text:
                save_note(self.cfg.notes_file, text)
                log.info("stored note: %.1f s audio, %d chars filed", secs, len(text))
            else:
                log.info("stored note: %.1f s audio, nothing in it", secs)
            reply(CTRL_DONE)
        except Exception as e:
            log.error("stored note not filed, the stick keeps it: %s", e)
            reply(CTRL_ERR)

    def _process(self, pcm: bytes, want_line: bool = False) -> tuple[int, bytes | None]:
        """(outcome, picture of the first line or None). The text lives only inside this function."""
        secs = len(pcm) / 2 / RATE
        peak = pcm_peak(pcm)
        if secs < self.cfg.min_seconds or peak < self.cfg.silence_peak:
            # Do not spend quota on an accidental tap or a muted (flat) stick.
            log.info("skipped: %.1f s, peak %d", secs, peak)
            self.notify("error")
            return OUT_SILENT, None
        t0 = time.monotonic()
        try:
            text = transcribe(pcm_to_wav(pcm), self.cfg, load_phrases(self.cfg.vocab_file))
        except TranscribeError as e:
            log.error("transcription failed (%.1f s audio): %s", secs, e)
            self.notify("error")
            return OUT_FAILED, None
        log.info("%.1f s audio -> %d chars in %.1f s%s", secs, len(text), time.monotonic() - t0,
                 f": {text}" if self.cfg.log_text else "")
        if not text:
            self.notify("error")
            return OUT_EMPTY, None
        if self.cfg.output == "type":
            pasted = type_text(text)
        else:
            pasted = paste_text(text, self.cfg.restore_clipboard)
        line = render_line(text, self.cfg.preview_font) if want_line else None
        if not pasted:
            self.notify("error")
            return OUT_NOT_PASTED, line
        return OUT_KEPT, line

    def run(self) -> int:
        self.main_thread_id = kernel32.GetCurrentThreadId()
        ok = user32.RegisterHotKey(None, HOTKEY_TOGGLE, MOD_CONTROL | MOD_NOREPEAT, VK_F12)
        ok2 = user32.RegisterHotKey(None, HOTKEY_QUIT, MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT, VK_F12)
        if not ok:
            log.error("Ctrl+F12 is taken by another program (WeType? AutoHotkey?)")
            self.notify("error")
            return 1
        if not ok2:
            log.warning("Ctrl+Shift+F12 (quit) is taken; end winvoice from Task Manager")
        log.info("ready: Ctrl+F12 to dictate, Ctrl+Shift+F12 to quit (%s, %s)",
                 self.cfg.backend, self.cfg.language)
        if self.cfg.wifi_port:
            try:
                StickServer(self.cfg, self.on_stick_recording).start()
            except ValueError as e:
                log.warning("network receiver for the stick is off: %s", e)
            except OSError as e:
                log.error("cannot listen on TCP port %d for the stick: %s", self.cfg.wifi_port, e)
        self.notify("ready")
        msg = wintypes.MSG()
        while user32.GetMessageW(ctypes.byref(msg), None, 0, 0) > 0:
            if msg.message == WM_HOTKEY and msg.wParam == HOTKEY_QUIT:
                break
            if (msg.message == WM_HOTKEY and msg.wParam == HOTKEY_TOGGLE) or \
               (msg.message == MSG_TOGGLE and self.recording and msg.wParam == self.generation):
                self.toggle()
        if self.recording:
            self.recorder.stop()
        log.info("quit")
        return 0


# --------------------------------------------------------------------------
# main
# --------------------------------------------------------------------------

def setup_logging(console: bool) -> None:
    base = os.environ.get("LOCALAPPDATA") or os.path.expanduser("~")
    d = os.path.join(base, "winvoice")
    os.makedirs(d, exist_ok=True)
    fh = logging.handlers.RotatingFileHandler(os.path.join(d, "winvoice.log"),
                                              maxBytes=512 * 1024, backupCount=2, encoding="utf-8")
    handlers: list[logging.Handler] = [fh]
    if console and sys.stderr is not None:
        handlers.append(logging.StreamHandler())
    logging.basicConfig(level=logging.INFO, handlers=handlers,
                        format="%(asctime)s %(levelname)s %(message)s")


def wifi_test(cfg: Config, cycle: bool = False) -> int:
    """Stage T of docs/WIFI-PLAN.md: no transcription, no keys needed. With cycle=True the answers go through
    every screen of the stick in turn: written down, not heard, failed, not pasted, no answer, written down + picture."""
    port = cfg.wifi_port or 47100
    cfg.wifi_port = port
    steps = [OUT_KEPT, OUT_SILENT, OUT_FAILED, OUT_NOT_PASTED, None, "line"] if cycle else [OUT_KEPT]
    state = {"n": 0, "step": 0}

    def got(pcm: bytes, reply, st: dict) -> None:
        name = f"wifi-test-{st['session']}.wav"
        with open(name, "wb") as f:
            f.write(pcm_to_wav(pcm))
        print(f"session {st['session']} from {st['ip']}: {st['seconds']:.1f} s audio, "
              f"{st['frames']} frames, {st['lost']} lost, sent in {st['wall']:.1f} s, "
              f"peak {pcm_peak(pcm)} -> {name}", flush=True)
        step = steps[state["step"] % len(steps)]
        state["step"] += 1
        if step is None:
            print("  (no answer on purpose: the stick should say it is not sure after about a minute)", flush=True)
            return
        outcome, line = (OUT_KEPT, None) if step == "line" else (step, None)
        if step == "line":
            line = render_line("測試 第%d筆" % (state["n"] + 1), cfg.preview_font)
        if outcome == OUT_KEPT:
            state["n"] += 1  # kept in memory only: the test never touches the real day count
        reply(CTRL_DONE if outcome in (OUT_KEPT, OUT_NOT_PASTED) else CTRL_ERR, outcome, state["n"], line)

    try:
        StickServer(cfg, got).start()
    except ValueError as e:
        print(f"Cannot start: {e}")
        return 1
    print(f"Waiting for the stick on TCP port {port}. Hold its front button and talk; Ctrl+C quits.")
    try:
        while True:
            time.sleep(1)
    except KeyboardInterrupt:
        return 0


# find_reply(OMSQ1 00..0f, "test-pairing-key", 47100); tools/test/setup_test.c and btmic check the same bytes
FIND_TEST_HEX = "4f4d535231fcb7dd9306f51012713b9314105d1c5e2ba6397e3123d84312861206414c1d86581a"


def selftest() -> int:
    """Checks that need no stick, keys or network: the records sent after a take, and the day count.
    The same cases (and the same bytes) as `btmic wifi-selftest` on the Mac."""
    import tempfile
    fails: list[str] = []

    def check(ok: bool, what: str) -> None:
        print(("ok   " if ok else "FAIL ") + what)
        if not ok:
            fails.append(what)

    check(result_record(OUT_NOT_PASTED, 0x1234, 1500) == bytes([0x52, 5, 0x34, 0x12, 0xE7, 0x03]),
          "R record layout, count capped at 999")
    check(line_record(1, 12, 16, bytes(32)) is None and line_record(1, 128, 33, bytes(16 * 33)) is None
          and line_record(1, 128, 16, bytes(5)) is None, "bad picture sizes are refused")
    rec = line_record(7, 128, 16, bytes([0xA5]) * 256)
    check(rec is not None and len(rec) == 6 + 256 and rec[:6] == bytes([0x4C, 7, 0, 128, 16, 0]), "L record layout")
    old = reply_records(0, OUT_KEPT, 7, 12, rec, CTRL_DONE)
    check(old == [bytes([0x43, 2, 7, 0])], "an old stick (caps 0) gets only the old status")
    check(all(len(r) <= 8 for r in old), "...and nothing longer than 8 bytes")
    check(reply_records(CAPS_RESULT, OUT_KEPT, 7, 12, rec, CTRL_DONE) == [bytes([0x52, 1, 7, 0, 12, 0]), bytes([0x43, 2, 7, 0])],
          "caps 1: R, then DONE")
    r3 = reply_records(CAPS_RESULT | CAPS_LINE, OUT_KEPT, 7, 12, rec, CTRL_DONE)
    check(len(r3) == 3 and r3[1] == rec and r3[2] == bytes([0x43, 2, 7, 0]), "caps 3: R, L, DONE")
    check(len(reply_records(3, OUT_FAILED, 7, 4, rec, CTRL_ERR)) == 2, "no picture for a failed take")
    check(reply_records(0, OUT_KEPT, 1, 4, rec, None) == [], "caps 0 and no status: nothing is sent")
    q = b"OMSQ1" + bytes(range(16))
    check((find_reply(q, b"test-pairing-key", 47100) or b"").hex() == FIND_TEST_HEX, "answer to the stick's search")
    check(find_reply(q[:-1], b"test-pairing-key", 47100) is None, "a malformed search is ignored")
    with tempfile.TemporaryDirectory() as d:
        path = os.path.join(d, "count.json")
        clock = [datetime.datetime(2026, 11, 11, 10, 0)]
        c = DayCounter(path, 4, lambda: clock[0])
        check(c.current() == 0 and c.bump() == 1 and c.bump() == 2, "counter starts at 0 and counts up")
        clock[0] = datetime.datetime(2026, 11, 12, 2, 30)
        check(c.current() == 2, "02:30 still belongs to the day before (the day starts at 04:00)")
        clock[0] = datetime.datetime(2026, 11, 12, 4, 30)
        check(c.current() == 0 and c.bump() == 1, "after 04:00 a new day starts at 1")
        with open(path, encoding="utf-8") as f:
            body = json.load(f)
        check(set(body) == {"day", "n"} and body["day"] == "2026-11-12", "count file holds only a date and a number")
        with open(path, "w", encoding="utf-8") as f:
            f.write("{broken")
        check(c.current() == 0 and c.bump() == 1, "a damaged count file starts again from 0")
    print("winvoice selftest passed" if not fails else f"winvoice selftest FAILED: {len(fails)}")
    return 1 if fails else 0


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="Ctrl+F12 dictation via Azure Speech or Groq")
    ap.add_argument("--config", help="path to winvoice.ini")
    ap.add_argument("--list-devices", action="store_true", help="list input devices")
    ap.add_argument("--test", action="store_true", help="record 5 s, transcribe, print")
    ap.add_argument("--file", help="transcribe a 16 kHz mono 16-bit WAV and print")
    ap.add_argument("--wifi-test", action="store_true",
                    help="wait for the stick over Wi-Fi, save each recording as a WAV and print stats")
    ap.add_argument("--cycle", action="store_true",
                    help="with --wifi-test: answer each take differently to see every screen of the stick")
    ap.add_argument("--selftest", action="store_true", help="check the reply records and the day count (no stick needed)")
    args = ap.parse_args(argv)
    setup_logging(console=True)

    if args.selftest:
        return selftest()

    if args.list_devices:
        import sounddevice as sd
        found = False
        for i, d in enumerate(sd.query_devices()):
            if d["max_input_channels"] > 0:
                found = True
                api = sd.query_hostapis(d["hostapi"])["name"]
                print(f"{i:3d}  {d['name']}  [{api}]")
        if not found:
            print(NO_MIC_HELP)
        return 0

    cfg = Config(args.config)
    if args.wifi_test:
        return wifi_test(cfg, cycle=args.cycle)
    errs = cfg.validate()
    if errs:
        for e in errs:
            log.error("config %s: %s", cfg.path, e)
        return 2
    phrases = load_phrases(cfg.vocab_file)
    if phrases and cfg.backend == "short":
        log.info("vocab.txt is ignored by backend=short (fast and groq use it)")

    if args.file:
        with open(args.file, "rb") as f:
            print(transcribe(f.read(), cfg, phrases))
        return 0

    if args.test:
        rec = Recorder(find_input_device(cfg.microphone))
        try:
            rec.start()
        except Exception as e:  # no microphone, device busy or blocked by privacy settings
            log.error("cannot open microphone: %s", e)
            print(NO_MIC_HELP)
            return 1
        print("Recording 5 s, talk now...")
        time.sleep(5)
        pcm = rec.stop()
        print(f"peak {pcm_peak(pcm)} (below {cfg.silence_peak} counts as silence)")
        t0 = time.monotonic()
        print(transcribe(pcm_to_wav(pcm), cfg, phrases))
        print(f"({time.monotonic() - t0:.1f} s)")
        return 0

    if not IS_WINDOWS:
        log.error("the hotkey mode only runs on Windows")
        return 1
    kernel32.CreateMutexW(None, False, "Local\\winvoice-ohmystick")
    if ctypes.get_last_error() == ERROR_ALREADY_EXISTS:
        log.error("winvoice is already running")
        return 1
    return App(cfg).run()


if __name__ == "__main__":
    sys.exit(main())
