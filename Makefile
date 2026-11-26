# FaultDojo — build with the QNX SDP 8.0 toolchain.
#   source <sdp>/qnxsdp-env.sh   (puts qcc on PATH)
#   make
QCC    ?= qcc
TARGET ?= gcc_ntox86_64
CFLAGS ?= -Wall -O2

all: faultdojo2 faultdojo_demo

faultdojo2: src/faultdojo2.c
	$(QCC) -V$(TARGET) $(CFLAGS) -o $@ $<

faultdojo_demo: src/faultdojo_demo.c src/faultdojo2.c
	$(QCC) -V$(TARGET) $(CFLAGS) -o $@ $<

clean:
	rm -f faultdojo2 faultdojo_demo

.PHONY: all clean
