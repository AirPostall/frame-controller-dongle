# Host tests (no ESP32 needed): make -C tools/host_test -f tests.mk
#   test_remap: remap engine, profile text format, names
#   test_io:    HID descriptor parser, HID/XInput/DualSense report packing, co-radio UART protocol,
#               Frame controller reports
CC ?= cc
CFLAGS ?= -std=c11 -O2 -g -Wall -Wextra -Werror -Wno-missing-field-initializers -D_DEFAULT_SOURCE
.DEFAULT_GOAL := run
M := ../../main
REMAP_SRC := $(M)/remap/remap.c $(M)/remap/names.c test_remap.c
IO_SRC := $(M)/input/hid_parse.c $(M)/output/hid_report.c $(M)/output/dualsense.c $(M)/input/coradio_proto.c \
          $(M)/input/frame_proto.c test_io.c

test_remap: $(REMAP_SRC) $(M)/remap/remap.h $(M)/input/input_state.h $(M)/output/pad_state.h
	$(CC) $(CFLAGS) -I$(M) -o $@ $(REMAP_SRC) -lm

test_io: $(IO_SRC) $(M)/input/hid_parse.h $(M)/output/hid_report.h $(M)/output/dualsense.h $(M)/input/coradio_proto.h \
         $(M)/input/frame_proto.h
	$(CC) $(CFLAGS) -I$(M) -o $@ $(IO_SRC)

.PHONY: run clean
run: test_remap test_io
	./test_remap
	./test_io

clean:
	rm -f test_remap test_io
