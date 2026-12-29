"""Plays a scripted meter on a pseudo terminal. argv: link path, scenario. 'steps' prints the time from the last byte of a
packet to the first changed screenshot of the graph's right edge and the digits."""
import os, pty, sys, time, tty, subprocess, hashlib
m, s = pty.openpty(); tty.setraw(s)
if os.path.lexists(sys.argv[1]): os.unlink(sys.argv[1])
os.symlink(os.ttyname(s), sys.argv[1])
def send(v, ol=0, rng="1", fn="3"): os.write(m, ("%s%05d%s%d00:0\r\n" % (rng, v, fn, ol)).encode())
if sys.argv[2] == "ol":
    for k in range(400):
        c = k % 24
        if c < 8: send(10000 + 40*c)
        elif c < 9: send(22000, 1)          # one OL, as while changing range
        elif c < 15: send(10300 - 50*(c-9))
        elif c < 20: send(22000, 1)         # probes open
        else: send(10100)
        time.sleep(.5)
else:
    for _ in range(int(sys.argv[3])*2): send(10000); time.sleep(.5)
    W = sys.argv[4]; res = []; v = 10000
    def grab():
        d = subprocess.run(["import", "-window", W, "-crop", "330x130+90+60", "rgb:-"], capture_output=True).stdout
        return hashlib.md5(d).digest()
    for k in range(12):
        time.sleep(.25); a = grab(); v += 137; t = time.time(); send(v)
        while True:
            t1 = time.time()
            if grab() != a: break
        res.append((time.time() - t) * 1000)
    print("packet to screen, incl. screenshot time, ms:", " ".join("%.0f" % x for x in res)); t = time.time(); grab(); print("one screenshot takes %.0f ms" % ((time.time() - t) * 1000), flush=True)
    while True: send(v); time.sleep(.5)
