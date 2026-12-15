#!/usr/bin/env python3
"""test_agent.py — test de bout en bout du RPC cdsm-agent (M0)."""

import os
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import time

MAGIC = 0x31425243
VERSION = 1
PING, SET, DEL, GET, LIST, STATUS, RESET, SUBSCRIBE, NOTIFY = 1, 2, 3, 4, 5, 6, 7, 8, 9
HDR = struct.Struct("<IHHI")

fails = 0
checks = 0


def ck(cond, label):
    global fails, checks
    checks += 1
    if not cond:
        print(f"FAIL: {label}")
        fails += 1


def request(sock, typ, payload=b""):
    sock.sendall(HDR.pack(MAGIC, VERSION, typ, len(payload)) + payload)
    hdr = recv_exact(sock, 12)
    magic, version, rtype, length = HDR.unpack(hdr)
    ck(magic == MAGIC and version == VERSION and rtype == typ, "en-tete de reponse")
    body = recv_exact(sock, length)
    ck(length >= 4, "reponse contient un statut")
    status = struct.unpack("<i", body[:4])[0]
    return status, body[4:]


def recv_exact(sock, n):
    buf = b""
    while len(buf) < n:
        b = sock.recv(n - len(buf))
        if not b:
            raise RuntimeError("connexion fermee")
        buf += b
    return buf


def pack_name(name):
    raw = name.encode()
    return struct.pack("<H", len(raw)) + raw


def wait_socket(path, deadline=5.0):
    end = time.time() + deadline
    while time.time() < end:
        if os.path.exists(path):
            s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            try:
                s.connect(path)
                s.close()
                return True
            except OSError:
                s.close()
        time.sleep(0.05)
    return False


def start_agent(binary, sock_path, extra=(), env=None):
    e = dict(os.environ)
    if env:
        e.update(env)
    return subprocess.Popen([binary, "--socket", sock_path, *extra], env=e,
                            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)


def stop_agent(proc):
    if proc.poll() is None:
        proc.send_signal(signal.SIGTERM)
    try:
        return proc.wait(timeout=5)
    except subprocess.TimeoutExpired:
        proc.kill()
        return proc.wait(timeout=5)


def parse_wire(wire):
    magic, fmt, flags, budget, max_seen, count, _reset_version = \
        struct.unpack_from("<4sHH IQ I Q", wire, 0)
    assert magic == b"CBV3" and fmt == 3 and flags == 0 and len(wire) >= 48
    off = 48
    entries = {}
    for _ in range(count):
        nlen, eflags, _res, vlen, version = struct.unpack_from("<BBHIQ", wire, off)
        off += 16
        origin = wire[off:off + 16]
        off += 16
        deleted_at = struct.unpack_from("<Q", wire, off)[0]
        off += 8
        name = wire[off:off + nlen].decode()
        off += nlen
        value = wire[off:off + vlen]
        off += vlen
        entries[name] = (eflags, version, value, origin, deleted_at)
    assert off == len(wire)
    return budget, max_seen, entries


def main():
    if len(sys.argv) != 2:
        print("usage: test_agent.py CHEMIN_AGENT")
        return 2
    binary = os.path.abspath(sys.argv[1])
    with tempfile.TemporaryDirectory(prefix="cbash-agent-") as td:
        sock_path = os.path.join(td, "agent.sock")
        proc = start_agent(binary, sock_path)
        if not wait_socket(sock_path):
            print("FAIL: socket agent non disponible")
            print(proc.stderr.read().decode(errors="replace"))
            stop_agent(proc)
            return 1

        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s.connect(sock_path)

        st, _ = request(s, PING)
        ck(st == 0, "PING")

        st, body = request(s, SET, pack_name("FOO") + struct.pack("<I", 3) + b"bar")
        ck(st == 0 and len(body) == 8 and struct.unpack("<Q", body)[0] == 1,
           "SET FOO v1")

        st, body = request(s, GET, pack_name("FOO"))
        ck(st == 0 and body[0] == 0 and struct.unpack_from("<Q", body, 4)[0] == 1,
           "GET FOO version")
        vlen = struct.unpack_from("<I", body, 12)[0]
        ck(vlen == 3 and body[20:23] == b"bar", "GET FOO valeur")

        st, body = request(s, SET, pack_name("FOO") + struct.pack("<I", 3) + b"baz")
        ck(st == 0 and struct.unpack("<Q", body)[0] == 2, "SET FOO v2")

        st, body = request(s, DEL, pack_name("FOO"))
        ck(st == 0 and struct.unpack("<Q", body)[0] == 3, "DEL FOO v3")
        st, body = request(s, GET, pack_name("FOO"))
        ck(st == 0 and body[0] == 1, "GET FOO tombe")

        st, _ = request(s, SET, pack_name("1bad") + struct.pack("<I", 1) + b"x")
        ck(st < 0, "SET nom invalide refuse")

        big = b"x" * (64 * 1024 + 1)
        st, _ = request(s, SET, pack_name("BIG") + struct.pack("<I", len(big)) + big)
        ck(st < 0, "SET valeur trop grande refusee")

        st, body = request(s, SET, pack_name("A") + struct.pack("<I", 1) + b"a")
        ck(st == 0, "SET A")
        st, body = request(s, SET, pack_name("B") + struct.pack("<I", 1) + b"b")
        ck(st == 0, "SET B")
        st, body = request(s, LIST)
        ck(st == 0, "LIST statut")
        budget, max_seen, entries = parse_wire(body)
        ck(budget == 1024 * 1024 and max_seen == 5, "LIST budget/max_seen")
        ck("A" in entries and "B" in entries and "FOO" in entries, "LIST contenu")
        ck(entries["FOO"][0] & 1 == 1, "LIST tombe FOO")

        st, body = request(s, STATUS)
        ck(st == 0 and len(body) == 20, "STATUS")
        ck(struct.unpack_from("<Q", body, 0)[0] == 5, "STATUS max_seen")
        ck(struct.unpack_from("<Q", body, 8)[0] == 3, "STATUS count")

        # Valeur binaire avec NUL : le transport RPC est octet-exact.
        binv = b"\x00\x01\x00\xff\xfe"
        st, body = request(s, SET, pack_name("BIN") + struct.pack("<I", len(binv)) + binv)
        ck(st == 0 and struct.unpack("<Q", body)[0] == 6, "SET BIN binaire (NUL)")
        st, body = request(s, GET, pack_name("BIN"))
        ck(st == 0 and body[0] == 0, "GET BIN binaire statut")
        vlen = struct.unpack_from("<I", body, 12)[0]
        ck(vlen == len(binv) and body[20:20 + vlen] == binv, "GET BIN binaire exact")

        # RESET : marqueur LWW, table videe, max_seen avance de 6 a 7.
        st, body = request(s, RESET)
        ck(st == 0 and len(body) == 8 and struct.unpack("<Q", body)[0] == 7,
           "RESET version 7")
        st, body = request(s, STATUS)
        ck(st == 0 and struct.unpack_from("<Q", body, 0)[0] == 7 and
           struct.unpack_from("<Q", body, 8)[0] == 0,
           "STATUS apres RESET (max_seen=7, count=0)")
        st, _ = request(s, GET, pack_name("FOO"))
        ck(st < 0, "GET FOO apres RESET -> introuvable")
        s.close()

        # SUBSCRIBE/NOTIFY : abonnement persistant puis mutation locale.
        subs = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        subs.settimeout(3.0)
        subs.connect(sock_path)
        st, body = request(subs, SUBSCRIBE)
        ck(st == 0 and len(body) == 8, "SUBSCRIBE repond la revision")
        init_rev = struct.unpack("<Q", body)[0]
        ck(init_rev == 7, "SUBSCRIBE revision initiale")
        mut = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        mut.connect(sock_path)
        st, _ = request(mut, SET, pack_name("NOTIF") + struct.pack("<I", 1) + b"x")
        ck(st == 0, "SET apres SUBSCRIBE")
        mut.close()
        hdr = recv_exact(subs, 12)
        magic, version, rtype, length = HDR.unpack(hdr)
        body = recv_exact(subs, length)
        ck(magic == MAGIC and version == VERSION and rtype == NOTIFY and length == 12,
           "trame NOTIFY recue")
        ck(struct.unpack("<i", body[:4])[0] == 0 and
           struct.unpack_from("<Q", body, 4)[0] == init_rev + 1,
           "NOTIFY porte la nouvelle revision")
        subs.close()

        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s.connect(sock_path)
        st, _ = request(s, 99)
        ck(st < 0, "type inconnu refuse")

        # Trame magique invalide : une reponse d'erreur puis fermeture.
        s.sendall(HDR.pack(0, VERSION, PING, 0))
        hdr = recv_exact(s, 12)
        _m, _v, _t, length = HDR.unpack(hdr)
        body = recv_exact(s, length)
        ck(struct.unpack("<i", body[:4])[0] < 0, "magic invalide refuse")
        s.close()

        # Un second agent sur le meme socket doit refuser de demarrer.
        proc2 = start_agent(binary, sock_path)
        try:
            rc2 = proc2.wait(timeout=3)
        except subprocess.TimeoutExpired:
            proc2.kill(); rc2 = proc2.wait()
        ck(rc2 != 0, "second agent refuse sur socket actif")

        rc = stop_agent(proc)
        ck(rc == 0, "arret propre SIGTERM")
        ck(not os.path.exists(sock_path), "socket retire a l'arret")

        # Budget serre : la premiere ecriture passe (84 o), la seconde est
        # refusee (union 116 o > 100).
        sock2 = os.path.join(td, "small.sock")
        proc3 = start_agent(binary, sock2, ("--budget", "110"))
        ck(wait_socket(sock2), "agent budget 110 demarre")
        s2 = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s2.connect(sock2)
        st, _ = request(s2, SET, pack_name("A") + struct.pack("<I", 3) + b"abc")
        ck(st == 0, "budget 110: A passe")
        st, _ = request(s2, SET, pack_name("B") + struct.pack("<I", 1) + b"x")
        ck(st < 0, "budget 110: B refuse")
        s2.close()
        ck(stop_agent(proc3) == 0, "arret agent budget 110")

        # GC automatique des tombes : intervalle 1 s, TTL 0.
        sock_gc = os.path.join(td, "gc.sock")
        proc4 = start_agent(binary, sock_gc,
                            env={"CBASH_GC_INTERVAL_S": "1",
                                 "CBASH_TOMBSTONE_TTL_S": "0"})
        ck(wait_socket(sock_gc), "agent GC demarre")
        s4 = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s4.connect(sock_gc)
        st, _ = request(s4, SET, pack_name("TMP") + struct.pack("<I", 1) + b"x")
        ck(st == 0, "GC: SET TMP")
        st, _ = request(s4, DEL, pack_name("TMP"))
        ck(st == 0, "GC: DEL TMP")
        st, body = request(s4, LIST)
        _, _, entries = parse_wire(body)
        ck("TMP" in entries and entries["TMP"][0] & 1 == 1,
           "GC: tombe presente avant purge")
        s4.close()
        time.sleep(2.0)
        s4 = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s4.connect(sock_gc)
        st, body = request(s4, LIST)
        _, _, entries = parse_wire(body)
        ck("TMP" not in entries, "GC automatique purge la tombe")
        st, body = request(s4, STATUS)
        ck(st == 0 and struct.unpack_from("<Q", body, 0)[0] == 2 and
           struct.unpack_from("<Q", body, 8)[0] == 0,
           "GC: max_seen inchange, count=0")
        s4.close()
        ck(stop_agent(proc4) == 0, "arret agent GC")

    if fails:
        print(f"test_agent : {fails} FAIL / {checks} assertions")
        return 1
    print(f"test_agent : PASS ({checks} assertions)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
