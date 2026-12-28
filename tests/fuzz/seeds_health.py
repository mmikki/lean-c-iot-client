#!/usr/bin/env python3
"""Seeds for fuzz_health: what a modem says, as Quectel's BG95 manual has it,
and the content of the domain `health` (fuzz_health.c).

    python3 -I tests/fuzz/seeds_health.py tests/fuzz/corpus/fuzz_health
"""
import pathlib
import sys

MODEM, INTERVAL = b"\x00", b"\x01"
GONE, RADIO_ON = "\x02", "\x03"


def time_s(seconds):
    return "\x01" + chr(seconds // 10)


START = ["OK"] * 4
HOME = ['+CEREG: 2,1,"1A2B","0100ABCD",8', "OK", "+CGREG: 2,0", "OK"]
NETWORK = ['+QNWINFO: "eMTC","24405","LTE BAND 20",6400', "OK"]
DATA = ["+CGACT: 1,1", "+CGACT: 2,0", "OK", "+CGPADDR: 1,10.76.51.180", "OK"]
LEVELS = ['+QCSQ: "eMTC",-52,-81,195,-10', "OK"]
UP = [*START, *HOME, *NETWORK, *DATA, *LEVELS, time_s(600)]

LINES = {
    "up": UP,
    "roaming": [*START, '+CEREG: 2,5,"1A2B","0100ABCD",8', "OK", "+CGREG: 2,0", "OK", *NETWORK, *DATA],
    "moved-cell": [*UP, '+CEREG: 1,"1A2B","0100ABCE",8', time_s(60)],
    "2g": [*START, "+CEREG: 2,0", "OK", '+CGREG: 2,1,"1A2B","0100ABCD",3,"01"', "OK",
           '+QNWINFO: "EDGE","24405","GSM 900",81', "OK", *DATA, '+QCSQ: "GSM",-70', "OK"],
    "nb-iot": [*START, *HOME, '+QNWINFO: "NBIoT","244053","LTE BAND 8",3740', "OK",
               '+QCSQ: "NBIoT",-80,-100,55,-14', "OK"],
    "no-service": [*UP, "+CEREG: 2", time_s(10), "+CEREG: 2,2", "OK", "+CGREG: 2,2", "OK",
                   "+QNWINFO: No Service", "OK", '+QCSQ: "NOSERVICE"', "OK", time_s(900)],
    "refused": [*UP, "+CEREG: 3", time_s(10), '+CEREG: 2,3,"1A2B","0100ABCD",8,0,15', "OK", "+CGREG: 2,0", "OK"],
    "refused-2g": [*UP, "+CGREG: 3", time_s(10), '+CGREG: 2,3,"1A2B","0100ABCD",3,"01",0,11', "OK"],
    "data-ended": [*UP, "+CGEV: NW DEACT 1", time_s(30), "+CGEV: PDN ACT 1", time_s(10), "+CGPADDR: 1,100.64.0.1", "OK"],
    "data-ended-ip": [*UP, '+CGEV: NW DEACT "IP","10.0.0.2",1'],
    "detached": [*UP, "+CGEV: NW DETACH", time_s(60)],
    "other-data": [*UP, "+CGEV: PDN DEACT 11", "+CGACT: 11,1"],
    "ipv6": [*UP, '+CGPADDR: 1,"2001:db8::1"'],
    "public": [*UP, "+CGPADDR: 1,8.8.8.8"],
    "restarted": [*UP, "RDY", *UP],
    "port-gone": [*UP, GONE, time_s(20), *UP],
    "radio-on": [*UP, RADIO_ON, time_s(10), *LEVELS],
    "error": [*START, "ERROR", "+CME ERROR: 30", time_s(10)],
    "no-answer": [time_s(10), time_s(10), time_s(2550)],
}

# Deterministic CBOR (RFC 8949, section 4.2).
CONTENT = {
    "interval-none": b"\xa0",
    "interval-hour": b"\xa1\x6ainterval_s\x19\x0e\x10",
    "interval-least": b"\xa1\x6ainterval_s\x19\x01\x2c",
    "interval-most": b"\xa1\x6ainterval_s\x1a\x00\x01\x51\x80",
    "interval-short": b"\xa1\x6ainterval_s\x18\x3c",
    "interval-text": b"\xa1\x6ainterval_s\x63600",
    "interval-other": b"\xa1\x65other\x19\x0e\x10",
    "interval-two": b"\xa2\x65other\x01\x6ainterval_s\x19\x0e\x10",
}


def main():
    out = pathlib.Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    for name, lines in LINES.items():
        (out / f"modem-{name}").write_bytes(MODEM + "\n".join(lines).encode("latin-1"))
    for name, content in CONTENT.items():
        (out / name).write_bytes(INTERVAL + content)


if __name__ == "__main__":
    main()
