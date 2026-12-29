"""Simulated UT61E on a pseudo terminal, linked at argv[1]. Two packets a second. Mode is read from the file argv[2]."""
import os, pty, sys, time, math, tty
m, s = pty.openpty(); tty.setraw(s)
if os.path.lexists(sys.argv[1]): os.unlink(sys.argv[1])
os.symlink(os.ttyname(s), sys.argv[1])
# name: range, center, amplitude, function, status, o1..o4
M = {"dcv":("1",12045,180,";","0","0","0",":","0"), "neg":("0",3300,300,";","4","0","0",":","0"),
 "mv":("4",1234,90,";","0","0","0","8","0"), "ohm":("1",9870,60,"3","0","0","0",":","0"), "diode":("0",5623,8,"1","0","0","0","0","0"),
 "ol":("0",22000,0,"3","1","0","0",":","0"), "cap":("3",10020,15,"6","0","0","0",":","0"), "hz":("0",5001,2,"2","0","0","0",":","0"),
 "cont":("0",35,10,"5","0","0","0","0","0"), "acma":("1",10350,900,"?","2","2","0","4","2"), "duty":("0",500,3,";","8","0","0","9","0")}
k = 0
while True:
    r,c,a,f,st,o1,o2,o3,o4 = M[open(sys.argv[2]).read().strip()]
    os.write(m, (r + "%05d" % (c + a*math.sin(k/5) + a*.15*math.sin(k*2.3)) + f+st+o1+o2+o3+o4 + "\r\n").encode()); k += 1; time.sleep(.5)
