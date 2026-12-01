#!/usr/bin/env python3
"""Fuzz the text / field parsers that read what other radios, phones and cards send.

    python3 tools/test/fuzz_parsers.py [rounds]     (Linux, g++; rounds default 2000000)

Takes the parser functions out of StandaloneApp.cpp and LxmfFields.h as they are, builds them
with AddressSanitizer and UndefinedBehaviourSanitizer and feeds them broken copies of real
messages, each in a heap block of exactly its size (so one byte too far is caught). Any memory
error, overflow or undefined operation stops the run with a report. Exit 0 = clean.
"""
import os, re, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
APP = open(os.path.join(ROOT, "src/boards/tdeck_Pro/StandaloneApp.cpp"), encoding="utf-8").read().replace("\r\n", "\n")
FLD = open(os.path.join(ROOT, "src/core/protocol/LxmfFields.h"), encoding="utf-8").read().replace("\r\n", "\n")


def fn(name):
    m = re.search(r"^(?:bool|int|uint32_t|void|size_t) %s\([^;{]*\) \{" % name, APP, re.M)
    if not m:
        sys.exit("not found: " + name)
    line_end = APP.index("\n", m.start())
    if APP[m.start():line_end].endswith("}"):
        return APP[m.start():line_end + 1]
    return APP[m.start():APP.index("\n}\n", m.start()) + 3]


def const(pattern):
    m = re.search(pattern, APP, re.M)
    if not m:
        sys.exit("not found: " + pattern)
    return m.group(0)


head = r'''
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <string>
#include <random>
'''
fields = "namespace f {\n" + FLD[FLD.index("constexpr uint8_t FieldGroup"):FLD.index("// Set by the app: called on the main loop")] + "}\n"
fields += "namespace f {\n" + FLD[FLD.index("// Add one entry (from makeTelemetryEntry)"):FLD.index("// A fields map holding only the audio field")] + "}\n"
parts = [head, fields]
for c in (r"^constexpr const char\* kCardPrefix.*$", r"^constexpr int kGrpMax.*$"):
    parts.append(const(c))
# whatever other constants the parsers use: every one-line constant with a fitting name
for m in re.finditer(r"^(?:constexpr|const) [^\n]*\b(?:kGrpCardPrefix|kLoc\w*|kBat\w*|kMark\w*)\b[^\n]*;", APP, re.M):
    if m.group(0).count("{") == m.group(0).count("}") and "(" not in m.group(0):
        parts.append(m.group(0).split("//")[0])
names = ["hexNib", "hexToHash", "cardParse", "grpCardParse", "locParse", "batParse", "markTypeOf", "markParse",
         "cotAttr", "cotTime", "cotUnescape", "myToYour"]
for n in names:
    if n == "markTypeOf" and not re.search(r"^int markTypeOf\(", APP, re.M):
        continue
    parts.append(fn(n).replace(" = nullptr", ""))
main = r'''
static std::mt19937 R(12345);
static uint32_t rnd(uint32_t n) { return R() % n; }
static const char* seeds[] = {
  "Contact card: My Dad\n0123456789abcdef0123456789abcdef",
  "Group card: MyFam #0123abcd 1/4\nMy Dad\n0123456789abcdef0123456789abcdef",
  "Group card: MyFam #0123abcd 9/9\nMy Dad\n0123456789abcdef0123456789abcdef",
  "My location: 29.42412, -98.48611 (+-10 m, 14:32). Battery 84%",
  "Loc: 29.42412, -98.48611 14:32 Bat 84%", "Bat: 84% 14:32", "My battery: 84% (14:32)",
  "Marker: hazard at 29.42412, -98.48611 (bridge out)", "Marker: camp at 1e308, -1e999 (x)",
  "<event version=\"2.0\" uid=\"ANDROID-1\" type=\"a-f-G-U-C\" time=\"2026-11-23T14:32:00Z\" stale=\"2026-11-23T14:42:00.123Z\"><point lat=\"29.38\" lon=\"-98.47\" hae=\"0\"/><detail><contact callsign=\"A&amp;B &lt;x&gt;\"/></detail></event>",
};
static std::string mutate(std::string s) {
  for (uint32_t k = rnd(6); k; k--) {
    switch (rnd(7)) {
      case 0: if (!s.empty()) s[rnd(s.size())] = (char)rnd(256); break;
      case 1: if (!s.empty()) s.erase(rnd(s.size())); break;
      case 2: s.insert(s.size() ? rnd(s.size()) : 0, rnd(300), (char)(32 + rnd(95))); break;
      case 3: if (!s.empty()) { size_t a = rnd(s.size()); s.erase(a, rnd(20)); } break;
      case 4: s += s.substr(0, rnd(s.size() + 1)); break;
      case 5: { const char* t = seeds[rnd(sizeof(seeds) / sizeof(*seeds))]; s.insert(s.size() ? rnd(s.size()) : 0, t); break; }
      case 6: { static const char* bad[] = {"-", "99999999999999999999", "nan", "inf", "#", "/", "%s%n", "&", "\n", "\""}; s.insert(s.size() ? rnd(s.size()) : 0, bad[rnd(10)]); break; }
    }
  }
  if (s.size() > 4000) s.resize(4000);
  return s;
}
int main(int argc, char** argv) {
  const long rounds = argc > 1 ? atol(argv[1]) : 2000000;
  long hits[10] = {};
  for (long i = 0; i < rounds; i++) {
    std::string s = mutate(seeds[rnd(sizeof(seeds) / sizeof(*seeds))]);
    char* z = (char*)malloc(s.size() + 1);            // text as the app hands it over: NUL at len
    memcpy(z, s.data(), s.size()); z[s.size()] = 0;
    const size_t len = s.size();
    uint8_t h[16], id[4]; char nm[24], gn[17], note[24], out[24]; int a, b; double la, lo; bool au;
    hits[0] += cardParse(z, len, h, nm, sizeof(nm));
    hits[1] += grpCardParse(z, len, id, gn, a, b, h, nm);
    hits[2] += locParse(z, len, la, lo, &au);
    hits[3] += batParse(z, len, a, &au);
    hits[4] += markParse(z, len, a, la, lo, note, sizeof(note));
    { char v[24]; if (cotAttr(z, "lat", v, sizeof(v))) hits[5]++; if (cotAttr(z, "callsign", v, sizeof(v))) cotUnescape(v); if (cotAttr(z, "time", v, sizeof(v))) hits[6] += cotTime(v) != 0; }
    myToYour(z, out, sizeof(out));
    { char tmp[40]; strncpy(tmp, z, 39); tmp[39] = 0; if (strlen(tmp) >= 32) hexToHash(tmp, h); }
    free(z);
    // message fields: a valid map, then broken
    uint8_t f0[256]; size_t n = 0;
    f::GroupTag tag; tag.seq = R(); strcpy(tag.name, "MyFam");
    f::Telemetry t; t.time = 1700000000; t.hasPosition = true; t.latitude = 43; t.longitude = -70; t.hasBattery = true; t.percent = 50;
    n = f::makeGroupField(tag, f0, sizeof(f0));
    if (rnd(2)) { uint8_t e[f::TelemetryEntryMax]; const size_t el = f::makeTelemetryEntry(t, e, sizeof(e)); if (rnd(2)) n = 0; n = f::appendFieldEntry(f0, n, sizeof(f0), e, el); }
    std::string fs((char*)f0, n);
    for (uint32_t k = rnd(8); k; k--) {
      if (fs.empty() || rnd(10) == 0) fs.push_back((char)R());
      else if (rnd(4)) fs[rnd(fs.size())] = rnd(3) ? (char)R() : (char)(0xC0 + rnd(32));
      else if (rnd(2)) fs.resize(rnd(fs.size() + 1));
      else fs.insert(rnd(fs.size()), rnd(40), (char)(0x80 + rnd(0x80)));
    }
    uint8_t* m = (uint8_t*)malloc(fs.size() ? fs.size() : 1);
    memcpy(m, fs.data(), fs.size());
    f::GroupTag g2; f::Telemetry t2;
    hits[7] += f::findGroup(m, fs.size(), g2);
    hits[8] += f::parseTelemetry(m, fs.size(), t2);
    free(m);
  }
  printf("fuzz: %ld rounds, no memory error. Parsed as valid: card %ld, group card %ld, location %ld, battery %ld, marker %ld, CoT %ld/%ld, group tag %ld, telemetry %ld\n",
         rounds, hits[0], hits[1], hits[2], hits[3], hits[4], hits[5], hits[6], hits[7], hits[8]);
}
'''
parts.append(main)
d = tempfile.mkdtemp()
src = os.path.join(d, "fuzz.cpp")
open(src, "w").write("\n".join(parts))
exe = os.path.join(d, "fuzz")
r = subprocess.run(["g++", "-std=c++17", "-O1", "-g", "-w", "-fsanitize=address,undefined,float-cast-overflow",
                    "-fno-sanitize-recover=all", src, "-o", exe])
if r.returncode:
    print(src)
    sys.exit(2)
sys.exit(subprocess.run([exe] + sys.argv[1:2]).returncode)
