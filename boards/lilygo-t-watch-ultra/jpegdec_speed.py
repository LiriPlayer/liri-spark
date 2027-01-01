# 25.12.2026 (video): JPEGDEC with -O2, everything else stays -Os (flash size).
# Ausfall: library not found -> message in the build log, decoder just stays slower.
Import("env")
hit = 0
for lb in env.GetLibBuilders():
    if lb.name == "JPEGDEC":
        lb.env.Replace(CCFLAGS=[f for f in lb.env.get("CCFLAGS", []) if f not in ("-Os", "-O1", "-O3")] + ["-O2"])
        hit += 1
print("jpegdec_speed: %d library with -O2" % hit)
