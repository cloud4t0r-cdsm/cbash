#!/usr/bin/env python3
"""test_transport.py — M1 : deux agents cbash reliés par libcdsm (loopback).

Vérifie : fusion LWW de clés concurrentes, convergence des tables, tombstone
et reprise après SIGKILL. Les interactions shell passent par cbash (check-m4).
"""
import os
import secrets
import select
import socket
import struct
import subprocess
import sys
import tempfile
import time

from test_agent import (HDR, MAGIC, VERSION, LIST, SET, GET, DEL, RESET, SUBSCRIBE,
                        NOTIFY, request, pack_name, parse_wire, wait_socket,
                        recv_exact)

fails = 0
checks = 0


def ck(cond, label):
    global fails, checks
    checks += 1
    if not cond:
        print(f"FAIL: {label}")
        fails += 1


def rpc(path, typ, payload=b""):
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.connect(path)
    try:
        return request(s, typ, payload)
    finally:
        s.close()


def rpc_set(path, name, value):
    st, body = rpc(path, SET, pack_name(name) + struct.pack("<I", len(value)) + value)
    return st


def list_entries(path):
    st, body = rpc(path, LIST)
    if st != 0:
        return None
    _, _, entries = parse_wire(body)
    return entries


def wait_both(sock_a, sock_b, pred, label, timeout=25.0):
    deadline = time.time() + timeout
    last = None
    while time.time() < deadline:
        ea = list_entries(sock_a)
        eb = list_entries(sock_b)
        last = (ea, eb)
        if ea is not None and eb is not None and pred(ea, eb):
            return True
        time.sleep(0.2)
    print(f"FAIL: {label} (timeout) dernier etat A={last[0]} B={last[1] if last else None}")
    global fails
    fails += 1
    return False


def main():
    if len(sys.argv) != 2:
        print("usage: test_transport.py AGENT")
        return 2
    agent = os.path.abspath(sys.argv[1])

    token = secrets.token_hex(16)
    cidr = "127.99.0.0/30"
    # Port propre a ce run (evite les collisions entre tests paralleles).
    port = str(10000 + secrets.randbelow(20000))
    procs = []
    with tempfile.TemporaryDirectory(prefix="cbash-m1-") as td:
        sock_a = os.path.join(td, "a.sock")
        sock_b = os.path.join(td, "b.sock")

        def start(ip, tag, sock, logname):
            env = dict(os.environ)
            env.update({
                "CDSM_LAB_LOCAL_IP": ip,
                "CDSM_LAB_SHM_TAG": tag,
                "CDSM_INIT_TIMEOUT_MS": "1500",
                "CDSM_AGENT_SYNC_TIMEOUT_MS": "4000",
            })
            log = open(os.path.join(td, logname), "wb")
            p = subprocess.Popen(
                [agent, "--socket", sock, "--token", token, "--cidr", cidr,
                 "--port", port, "--budget", "4096"],
                env=env, cwd=td, stdout=log, stderr=log)
            procs.append((p, log))
            return p, log

        def stop_proc(p, log, hard=False):
            if p.poll() is None:
                if hard:
                    p.kill()
                else:
                    p.terminate()
            try:
                p.wait(timeout=8)
            except subprocess.TimeoutExpired:
                p.kill(); p.wait()
            log.close()

        p_a, log_a = start("127.99.0.1", f"m1a{os.getpid()}", sock_a, "a.log")
        ck(wait_socket(sock_a, 10.0), "agent A pret")
        p_b, log_b = start("127.99.0.2", f"m1b{os.getpid()}", sock_b, "b.log")
        ck(wait_socket(sock_b, 10.0), "agent B pret")

        # Laisser aux deux agents le temps d'un scan (10 s) pour se découvrir.
        time.sleep(12.0)

        # Abonnement persistant sur B : un SET sur A, converge par merge, et
        # l'agent B doit envoyer un NOTIFY a son abonne local.
        sub_b = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        sub_b.connect(sock_b)
        sub_b.sendall(HDR.pack(MAGIC, VERSION, SUBSCRIBE, 0))
        hdr = recv_exact(sub_b, 12)
        _m, _v, rtype, length = HDR.unpack(hdr)
        body = recv_exact(sub_b, length)
        ck(rtype == SUBSCRIBE and struct.unpack("<i", body[:4])[0] == 0,
           "SUBSCRIBE sur B")
        ck(rpc_set(sock_a, "NOTIFL", b"v") == 0, "SET NOTIFL sur A")
        got_notify = False
        deadline = time.time() + 25.0
        while time.time() < deadline:
            r, _, _ = select.select([sub_b], [], [], 0.5)
            if r:
                hdr = recv_exact(sub_b, 12)
                _m, _v, rtype, length = HDR.unpack(hdr)
                body = recv_exact(sub_b, length)
                if rtype == NOTIFY and length == 12 and \
                        struct.unpack("<i", body[:4])[0] == 0:
                    got_notify = True
                    break
        ck(got_notify, "NOTIFY apres merge distant sur B")
        sub_b.close()

        ck(rpc_set(sock_a, "AKEY", b"un") == 0, "SET AKEY sur A")
        ck(rpc_set(sock_b, "BKEY", b"deux") == 0, "SET BKEY sur B")
        wait_both(sock_a, sock_b,
                  lambda a, b: "AKEY" in a and "BKEY" in a and
                               "AKEY" in b and "BKEY" in b,
                  "convergence de cles concurrentes")
        ea = list_entries(sock_a)
        eb = list_entries(sock_b)
        if ea and eb and "AKEY" in ea and "BKEY" in ea and "AKEY" in eb and "BKEY" in eb:
            ck(ea["AKEY"][2] == b"un" and eb["AKEY"][2] == b"un", "valeur AKEY sur A et B")
            ck(ea["BKEY"][2] == b"deux" and eb["BKEY"][2] == b"deux", "valeur BKEY sur A et B")

        # Même clé en concurrence : les deux doivent converger vers la même
        # valeur (gagnant LWW déterministe).
        ck(rpc_set(sock_a, "X", b"fromA") == 0, "SET X sur A")
        ck(rpc_set(sock_b, "X", b"fromB") == 0, "SET X sur B")
        wait_both(sock_a, sock_b,
                  lambda a, b: "X" in a and "X" in b and a["X"][2] == b["X"][2],
                  "convergence meme cle X")
        ea = list_entries(sock_a)
        eb = list_entries(sock_b)
        if ea and eb and "X" in ea and "X" in eb:
            ck(ea["X"][2] == eb["X"][2] and ea["X"][2] in (b"fromA", b"fromB"),
               "gagnant LWW identique sur A et B")

        # Tombstone propagée.
        st, _ = rpc(sock_a, DEL, pack_name("AKEY"))
        ck(st == 0, "DEL AKEY sur A")
        wait_both(sock_a, sock_b,
                  lambda a, b: "AKEY" in a and "AKEY" in b and
                               (a["AKEY"][0] & 1) and (b["AKEY"][0] & 1),
                  "propagation tombstone AKEY")

        # M2 : redémarrage brutal (SIGKILL) de B alors que A garde l'état.
        # La barrière de synchronisation doit charger max_seen avant la
        # première écriture et le socket/segment périmés doivent être repris.
        stop_proc(p_b, log_b, hard=True)
        p_b, log_b = start("127.99.0.2", f"m1b{os.getpid()}", sock_b, "b2.log")
        ck(wait_socket(sock_b, 15.0), "agent B redemarre")
        ck(rpc_set(sock_b, "RKEY", b"apres-restart") == 0, "SET RKEY juste apres redemarrage B")
        wait_both(sock_a, sock_b,
                  lambda a, b: "RKEY" in a and "RKEY" in b and
                               a["RKEY"][2] == b"apres-restart" and
                               "BKEY" in b and "AKEY" in b and (b["AKEY"][0] & 1),
                  "RKEY apres redemarrage conserve + etat A recharge")
        ea = list_entries(sock_a)
        eb = list_entries(sock_b)
        if ea and eb:
            ck(ea.get("RKEY", (0, 0, None))[2] == b"apres-restart", "A voit RKEY")
            ck("BKEY" in eb and eb["BKEY"][2] == b"deux", "B a recharge BKEY")
            ck("AKEY" in eb and (eb["AKEY"][0] & 1), "B a recharge la tombe AKEY")

        # Reset propage en ligne (marqueur LWW) : les deux tables se vident,
        # puis les ecritures posterieures se synchronisent normalement.
        st, body = rpc(sock_a, RESET)
        ck(st == 0 and len(body) == 8 and struct.unpack("<Q", body)[0] > 0,
           "RESET sur A")
        wait_both(sock_a, sock_b,
                  lambda a, b: a == {} and b == {},
                  "propagation du reset A/B")
        ea = list_entries(sock_a)
        eb = list_entries(sock_b)
        ck(ea == {} and eb == {}, "tables vides apres reset propage")
        ck(rpc_set(sock_a, "REBORN", b"ok") == 0, "SET apres reset")
        wait_both(sock_a, sock_b,
                  lambda a, b: "REBORN" in a and "REBORN" in b and
                               a["REBORN"][2] == b"ok",
                  "convergence apres reset")
        ea = list_entries(sock_a)
        eb = list_entries(sock_b)
        ck(ea is not None and eb is not None and
           ea.get("REBORN", (None, None, None))[2] == b"ok" and
           eb.get("REBORN", (None, None, None))[2] == b"ok",
           "valeur post-reset converge")

        # Remise a zero documentee : arret propre de TOUS les agents
        # (cdsm_cleanup retire les segments SHM), puis redemarrage : les
        # tables repartent vides, y compris sans les tombes accumulees.
        stop_proc(p_a, log_a)
        stop_proc(p_b, log_b)
        procs.clear()
        ck(not os.path.exists(sock_a) and not os.path.exists(sock_b),
           "sockets retires apres arret complet")
        p_a, log_a = start("127.99.0.1", f"m1a{os.getpid()}", sock_a, "a-reset.log")
        p_b, log_b = start("127.99.0.2", f"m1b{os.getpid()}", sock_b, "b-reset.log")
        ck(wait_socket(sock_a, 15.0) and wait_socket(sock_b, 15.0),
           "agents redemarres apres reset")
        time.sleep(1.0)
        ea = list_entries(sock_a)
        eb = list_entries(sock_b)
        ck(ea == {} and eb == {}, "reset complet : tables vides apres redemarrage")

        for p, log in procs:
            if not log.closed:
                stop_proc(p, log)
        procs.clear()

        if fails:
            for name in ("a.log", "b.log"):
                path = os.path.join(td, name)
                print(f"--- {name} ---")
                print(open(path, encoding="utf-8", errors="replace").read()[-2000:])

    if fails:
        print(f"test_transport : {fails} FAIL / {checks} assertions")
        return 1
    print(f"test_transport : PASS ({checks} assertions)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
