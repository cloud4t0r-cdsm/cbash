#!/usr/bin/env python3
"""test_auth.py — autorisation du socket cdsm-agent entre uid différents.

Exécuté en root (ou avec setpriv) : l'agent tourne sous l'uid `nobody` avec un
groupe primaire choisi ; le client reste root. On vérifie qu'un membre du
groupe autorisé est accepté et qu'un client hors groupe est refusé par
SO_PEERCRED/SO_PEERGROUPS.
"""
import grp
import os
import pwd
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time

MAGIC = 0x31425243
VERSION = 1
PING, SET, GET = 1, 2, 4
HDR = struct.Struct("<IHHI")

fails = 0
checks = 0


def ck(cond, label):
    global fails, checks
    checks += 1
    if not cond:
        print(f"FAIL: {label}")
        fails += 1


def recv_exact(sock, n):
    buf = b""
    while len(buf) < n:
        b = sock.recv(n - len(buf))
        if not b:
            raise RuntimeError("connexion fermee")
        buf += b
    return buf


def rpc(sock, typ, payload=b""):
    sock.sendall(HDR.pack(MAGIC, VERSION, typ, len(payload)) + payload)
    hdr = recv_exact(sock, 12)
    magic, version, rtype, length = HDR.unpack(hdr)
    body = recv_exact(sock, length)
    if (magic, version, rtype) != (MAGIC, VERSION, typ) or length < 4:
        raise RuntimeError("reponse invalide")
    return struct.unpack("<i", body[:4])[0], body[4:]


def pack_name(name):
    raw = name.encode()
    return struct.pack("<H", len(raw)) + raw


def wait_socket(path, deadline=5.0):
    end = time.time() + deadline
    while time.time() < end:
        if os.path.exists(path):
            try:
                s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                s.connect(path)
                s.close()
                return True
            except OSError:
                pass
        time.sleep(0.05)
    return False


def start_uid(agent, sock, uid, gid, group):
    cmd = ["setpriv", f"--reuid={uid}", f"--regid={gid}", "--clear-groups",
           agent, "--socket", sock, "--group", group]
    return subprocess.Popen(cmd, stdout=subprocess.DEVNULL,
                            stderr=subprocess.PIPE, text=True)


def stop(proc):
    if proc.poll() is None:
        proc.terminate()
    try:
        proc.wait(timeout=5)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait()
    return proc.stderr.read() if proc.stderr else ""


def main():
    if len(sys.argv) != 2:
        print("usage: test_auth.py CHEMIN_AGENT")
        return 2
    if os.geteuid() != 0 or not shutil.which("setpriv"):
        print("test_auth : SKIP (root et setpriv requis)")
        return 0
    agent = os.path.abspath(sys.argv[1])
    nobody = pwd.getpwnam("nobody")
    authorized = grp.getgrgid(os.getgid()).gr_name
    forbidden = None
    client_gids = {os.getgid(), *os.getgroups()}

    for g in grp.getgrall():
        if g.gr_gid not in client_gids and g.gr_gid != nobody.pw_gid:
            forbidden = g
            break
    if forbidden is None:
        print("test_auth : SKIP (aucun groupe distinct disponible)")
        return 0

    with tempfile.TemporaryDirectory(prefix="cbash-auth-") as td:
        os.chmod(td, 0o777)

        # 1) Agent uid nobody / groupe du client (root -> root) : accepté.
        sock_ok = os.path.join(td, "ok.sock")
        proc = start_uid(agent, sock_ok, nobody.pw_uid, grp.getgrnam(authorized).gr_gid,
                         authorized)
        ck(wait_socket(sock_ok), "agent (uid distinct, groupe autorise) demarre")
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s.connect(sock_ok)
        st, _ = rpc(s, PING)
        ck(st == 0, "client membre du groupe autorise accepte")
        st, body = rpc(s, SET, pack_name("AUTH") + struct.pack("<I", 2) + b"ok")
        ck(st == 0 and len(body) == 8, "SET accepte par le groupe")
        st, body = rpc(s, GET, pack_name("AUTH"))
        ck(st == 0 and body[0] == 0 and body[20:22] == b"ok", "GET valeur")
        s.close()
        log = stop(proc)
        ck("pret socket=" in log, "agent autorise log pret")

        # 2) Agent uid nobody / groupe distinct : refusé par SO_PEERCRED/GROUPS.
        sock_ko = os.path.join(td, "ko.sock")
        proc = start_uid(agent, sock_ko, nobody.pw_uid, forbidden.gr_gid,
                         forbidden.gr_name)
        ck(wait_socket(sock_ko), "agent (uid distinct, autre groupe) demarre")
        rejected = False
        try:
            s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            s.connect(sock_ko)
            st, _ = rpc(s, PING)
            rejected = st != 0
            s.close()
        except (OSError, RuntimeError):
            rejected = True
        ck(rejected, "client hors groupe refuse")
        log = stop(proc)
        ck(f"refus uid={os.getuid()}" in log, "journal du refus present")

    if fails:
        print(f"test_auth : {fails} FAIL / {checks} assertions")
        return 1
    print(f"test_auth : PASS ({checks} assertions)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
