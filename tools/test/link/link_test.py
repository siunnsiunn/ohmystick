#!/usr/bin/env python3
"""The stick's real Wi-Fi code (built for Linux, stick.c) against the real winvoice.py server.

The stick speaks numbered 20 ms frames. A frame counts as delivered only when the computer has
confirmed the recording that holds it; at the end every spoken frame must have been delivered, no
matter where the connection was cut. Usage: link_test.py <stick program>
"""
import argparse, os, random, socket, struct, subprocess, sys, threading, time
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..")
sys.path.insert(0, os.path.join(ROOT, "tools", "winvoice"))
import winvoice as wv  # noqa: E402

wv.log.disabled = True
KEY = "test-pairing-key"


class Computer:
    """winvoice's StickServer with scripted answers. `answers` applies to live takes, one after another."""

    def __init__(self, port, stores=True, key=KEY, answers=()):
        cfg = wv.Config("/nonexistent")
        cfg.wifi_port, cfg.wifi_key, cfg.stick_notes = port, key, stores
        self.port, self.answers = port, list(answers)
        self.live, self.stored, self.conns, self.off = [], [], [], False
        srv = wv.StickServer(cfg, self.got)
        serve = srv._serve

        def tracked(conn, ip):
            if self.off:
                conn.close()
                return
            self.conns.append(conn)
            serve(conn, ip)
        srv._serve = tracked
        srv.start()

    def got(self, pcm, reply, stats):
        n = len(pcm) // 640
        frames = [struct.unpack_from("<h", pcm, i * 640)[0] for i in range(n)]
        if stats["stored"]:
            self.stored.append(frames)
            reply(wv.CTRL_DONE)
            return
        a = self.answers.pop(0) if self.answers else wv.OUT_KEPT
        if a is None:
            return
        self.live.append((a, frames))
        reply(wv.CTRL_DONE if a == wv.OUT_KEPT else wv.CTRL_ERR, a, 1)

    def cut(self):
        for c in self.conns:
            try:
                c.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
        self.conns.clear()

    def delivered(self):
        out = set()
        for a, f in self.live:
            if a == wv.OUT_KEPT:
                out.update(f)
        for f in self.stored:
            out.update(f)
        return out


class Stick:
    def __init__(self, port, host="", key=KEY):
        self.p = subprocess.Popen([ARGS.stick], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        STICKS.append(self.p)
        for k, v in (("ssid", "net"), ("pass", "password"), ("psk", key), ("host", host), ("port", str(port))):
            self.ask(f"set {k} {v}")
        self.ask("enter")
        time.sleep(0.2)
        self.ask("net up")

    def ask(self, line):
        self.p.stdin.write(line + "\n")
        self.p.stdin.flush()
        return self.p.stdout.readline().strip()

    def state(self):
        return {k: int(v) for k, v in (x.split("=") for x in self.ask("state").split())}

    def wait(self, what, limit, **want):
        end = time.time() + limit
        while time.time() < end:
            s = self.state()
            if all(s[k] == v for k, v in want.items()):
                return s
            time.sleep(0.05)
        raise AssertionError(f"{what}: wanted {want}, still {self.state()} after {limit} s")

    def ready(self, limit=12):
        return self.wait("ready", limit, ui=READY)

    def say(self, n):
        assert self.ask(f"say {n}") == "1", "the stick did not start recording"

    def spoken(self):
        self.wait("stop talking", 40, saying=0)
        return self.state()["said"]


READY, PEER, WIFI = 5, 4, 3
STICKS = []


def whole(pc, stick, limit=30):
    said = stick.spoken()
    stick.wait("nothing left on the stick", limit, pending=0, kept=0)
    end = time.time() + limit
    want = set(range(said))
    while not want <= pc.delivered() and time.time() < end:
        time.sleep(0.1)
    missing = want - pc.delivered()
    assert not missing, f"{len(missing)} of {said} frames never arrived"
    return said


def t_normal(port):
    pc = Computer(port); s = Stick(port); s.ready(); s.say(80)
    n = whole(pc, s)
    assert len(pc.live) == 1 and not pc.stored and len(pc.live[0][1]) == n + 1
    return f"{n} frames live, no address typed"


def t_cut_while_talking(port):
    pc = Computer(port); s = Stick(port); s.ready(); s.say(200); time.sleep(0.8); pc.cut()
    n = whole(pc, s)
    assert not pc.live and len(pc.stored) == 1 and len(pc.stored[0]) == n + 1, "should arrive as one whole note"
    return f"cut in the middle: all {n} frames arrived as one note"


def t_wifi_gone(port):
    pc = Computer(port); s = Stick(port); s.ready(); s.say(200); time.sleep(0.5); pc.off = True; pc.cut(); s.ask("net down 200")
    s.spoken(); s.wait("kept on the stick", 5, pending=1, ui=WIFI); time.sleep(1); pc.off = False; s.ask("net up")
    return f"Wi-Fi gone for a while: all {whole(pc, s)} frames arrived"


def t_no_answer(port):
    pc = Computer(port, answers=[None]); s = Stick(port); s.ready(); s.say(60)
    t = time.time(); n = whole(pc, s, 45)
    assert len(pc.stored) == 1
    return f"computer never answered: {n} frames sent again after {(time.time() - t) * 2:.0f} s"


def t_transcription_failed(port):
    pc = Computer(port, answers=[wv.OUT_FAILED]); s = Stick(port); s.ready(); s.say(60)
    n = whole(pc, s); assert len(pc.stored) == 1 and len(pc.stored[0]) == n + 1
    return "transcription failed: kept and sent again as a note"


def t_silent_is_dropped(port):
    pc = Computer(port, answers=[wv.OUT_SILENT]); s = Stick(port); s.ready(); s.say(60); s.spoken(); time.sleep(1.5)
    assert s.state()["pending"] == 0 and not pc.stored
    return "nothing heard: not kept"


def t_old_computer(port):
    pc = Computer(port, stores=False, answers=[wv.OUT_FAILED]); s = Stick(port); s.ready(); s.say(60); s.spoken()
    s.wait("kept", 5, pending=1); time.sleep(4)
    assert s.state()["pending"] == 1 and not pc.stored, "a stored note went to a computer that would paste it"
    return "a computer that would paste notes at the cursor gets none"


def t_wrong_key(port):
    Computer(port, key="another-pairing-key"); s = Stick(port, host="127.0.0.1")
    s.wait("mismatch shown", 8, mismatch=1, ui=PEER)
    return "wrong pairing code is recognised as such"


def t_address_changed(port):
    pc = Computer(port); s = Stick(port, host="127.255.255.254:bad")
    t = time.time(); s.ready(20); s.say(40); whole(pc, s)
    return f"typed address no longer valid: found again in {time.time() - t:.1f} s"


def t_random_cuts(port, seed):
    r = random.Random(seed); pc = Computer(port); s = Stick(port); cuts = 0
    for _ in range(6):
        s.ready(20); s.say(r.randint(20, 160)); time.sleep(r.uniform(0, 1.4))
        if r.random() < 0.8:
            pc.cut(); cuts += 1
        s.spoken()
        if r.random() < 0.5:                       # and again while the note is on its way
            time.sleep(r.uniform(0, 1.5)); pc.cut(); cuts += 1
    n = whole(pc, s, 40)
    return f"seed {seed}: 6 takes, {cuts} cuts, all {n} frames arrived"


def t_form(port):
    s = Stick(port, key="x"); page = s.ask("form")
    assert 'name=psk' in page and "已幫你產生一組" in page
    assert "至少要 12 個字" in s.ask("form ssid=home&pass=password&psk=short&host=&port=")
    assert "至少 8 個字" in s.ask("form ssid=home&pass=short&psk=long-enough-key&host=&port=")
    assert "請填 Wi-Fi 名稱" in s.ask("form ssid=&pass=&psk=long-enough-key&host=&port=")
    assert "已儲存" in s.ask("form ssid=caf%C3%A9&pass=&psk=long-enough-key&host=&port=")
    return "bad settings are refused with a reason; good ones are saved"


if __name__ == "__main__":
    ap = argparse.ArgumentParser(); ap.add_argument("stick"); ap.add_argument("--seeds", type=int, default=6); ap.add_argument("--port", type=int, default=21100); ARGS = ap.parse_args()
    jobs = [(f.__name__, f, ()) for f in (t_normal, t_cut_while_talking, t_wifi_gone, t_no_answer, t_transcription_failed, t_silent_is_dropped,
                                          t_old_computer, t_wrong_key, t_address_changed, t_form)]
    jobs += [("t_random_cuts", t_random_cuts, (i,)) for i in range(ARGS.seeds)]
    bad = 0

    def run(i):
        name, fn, extra = jobs[i]
        try:
            return True, name, fn(ARGS.port + i, *extra)
        except Exception as e:  # noqa: BLE001
            return False, name, f"{type(e).__name__}: {e}"
    with ThreadPoolExecutor(8) as ex:
        for ok, name, text in ex.map(run, range(len(jobs))):
            bad += not ok
            print(("ok   " if ok else "FAIL ") + name + ": " + text, flush=True)
    print("link_test passed" if not bad else f"link_test FAILED: {bad}")
    sys.stdout.flush()
    for p in STICKS:
        p.kill()
    os._exit(1 if bad else 0)
