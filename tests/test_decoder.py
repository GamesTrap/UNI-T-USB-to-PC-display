"""Compares our decoder with the independent pklaus/ut61e_python parser for every
function/range/flag combination. Usage: python3 -I test_decoder.py ./decode_cli path/to/es51922.py"""
import sys, subprocess, itertools, importlib.util, random
spec = importlib.util.spec_from_file_location("ref", sys.argv[2]); ref = importlib.util.module_from_spec(spec); spec.loader.exec_module(ref)
random.seed(1); pk = []
for fn, rg, st, o1, o2, o3, o4 in itertools.product("0123569;=?", "01234567", range(16), (0,2,4,8), (0,8), range(16), (0,1,2,4)):
    pk.append(rg + "%05d" % random.randrange(22001) + fn + "".join(chr(48+x) for x in (st,o1,o2,o3,o4)))
out = subprocess.run([sys.argv[1]], input="\n".join(pk)+"\n", capture_output=True, text=True, check=True).stdout.splitlines()
assert len(out) == len(pk)
names = dict(voltage="VOLTAGE", current="CURRENT", resistance="RESISTANCE", continuity="CONTINUITY", diode="DIODE", capacitance="CAPACITANCE", frequency="FREQUENCY", duty_cycle="DUTY CYCLE")
bad = both = 0; notes = {}
for p, o in zip(pk, out):
    try: r = ref.parse(p.encode())
    except (KeyError, ValueError): r = None
    vahz = (ord(p[10]) & 1)
    if vahz and p[6] in "3516":   # Hz flag with a non V/A dial position cannot come from the meter
        continue
    if r is None or o == "ERR":
        if r is None and o.startswith("DUTY"): continue  # we accept any range byte for duty cycle; it is unused
        if (r is None) != (o == "ERR"): notes[("ref" if r else "ours", p[6], p[0])] = p; bad += 1
        continue
    both += 1
    mode, text, unit, val, fl = o.split("|")
    want = names[r["mode"]]
    if r["mode"] in ("voltage","current") and r["current"]: want = r["current"] + " " + want
    ok = mode == want and unit == r["display_unit"]
    ok &= fl == "%d%d%d%d%d%d" % (r["range"]=="auto", r["hold"], r["relative"], r["peak"]=="max", r["peak"]=="min", r["battery_low"])
    if r["operation"] == "normal": ok &= float(text) == float(r["display_value"]) and abs(float(val)-r["value"]) <= 1e-5*abs(r["value"])
    else: ok &= text in ("OL","UL")
    if not ok:
        bad += 1
        if bad < 6: print(p, o, r)
print("packets", len(pk), "decoded by both", both, "mismatches", bad, notes)
sys.exit(bad != 0)
