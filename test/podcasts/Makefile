CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra -Werror -std=gnu11
CPPFLAGS += -Istubs

TARGET = test_podcasts
SOURCES = test_podcasts.c ../../apps/podcasts.c
HEADERS = $(wildcard stubs/*.h)

.PHONY: all check clean

all: $(TARGET)

$(TARGET): $(SOURCES) $(HEADERS)
	$(CC) $(CPPFLAGS) $(CFLAGS) $< -o $@

check: $(TARGET)
	./$(TARGET)

clean:
	rm -f $(TARGET)
