CC ?= gcc
CFLAGS ?= -O3 -Wall -Wextra -std=gnu11 -pthread
LDFLAGS ?= -pthread
LDLIBS ?= -lwayland-client -ldl -lm

TARGET = fishrecord-capture
SRCS = fishrecord-capture.c lipstick-recorder-protocol.c

all: $(TARGET)

$(TARGET): $(SRCS) lipstick-recorder-client-protocol.h
	$(CC) $(CFLAGS) -o $@ $(SRCS) $(LDFLAGS) $(LDLIBS)

clean:
	rm -f $(TARGET) *.o

.PHONY: all clean
