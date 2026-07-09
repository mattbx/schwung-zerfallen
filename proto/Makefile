# Zerfallen desktop prototype
# Builds natively on macOS/Linux. No dependencies beyond libm.
# dr_wav.h is auto-fetched on first build.

CC      ?= cc
CFLAGS  ?= -O2 -Wall -Wextra -Wno-unused-parameter
LDLIBS   = -lm

SRC = harness.c ../src/dsp/zerfallen_core.c

zf_proto: $(SRC) ../src/dsp/zerfallen_core.h dr_wav.h
	$(CC) $(CFLAGS) $(SRC) -o $@ $(LDLIBS)

dr_wav.h:
	curl -sSL -o $@ https://raw.githubusercontent.com/mackron/dr_libs/master/dr_wav.h

.PHONY: tone clean
tone: zf_proto
	./zf_proto --tone /tmp/zf_tone_test.wav --len 4 --fb 0.99 --age 0.25 --tail 180

clean:
	rm -f zf_proto
