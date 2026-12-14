CC      ?= cc
AR      ?= ar
CFLAGS  ?= -O2 -g
CPPFLAGS += -Iinclude
WARN    := -std=c11 -Wall -Wextra -Werror

BUILD   := build
LIB     := $(BUILD)/libcbashvars.a
OBJS    := $(BUILD)/vars.o $(BUILD)/client.o
TESTBIN := $(BUILD)/test_vars
AGENT   := $(BUILD)/cdsm-agent
BUILTIN := $(BUILD)/sharedvars.so
BASH_INC := -I/usr/include/bash -I/usr/include/bash/include -I/usr/include/bash/builtins
CDSM_DIR ?= ../libcdsm
CDSM_INC := -I$(CDSM_DIR)/include
CDSM_LIBDIR := $(abspath $(CDSM_DIR)/build/src/.libs)
CDSM_LIBS := -L$(CDSM_LIBDIR) -lcdsm -Wl,-rpath,$(CDSM_LIBDIR) -lssl -lcrypto -lz -lpthread

.PHONY: all check check-all check-asan check-agent check-builtin check-transport check-socket clean

all: $(LIB) $(AGENT) $(BUILTIN)

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/vars.o: libvars/vars.c include/cbash_vars.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -fPIC -c libvars/vars.c -o $@

$(BUILD)/client.o: libvars/client.c include/cbash_client.h include/cbash_rpc.h \
		include/cbash_vars.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -fPIC -c libvars/client.c -o $@

$(LIB): $(OBJS)
	$(AR) rcs $@ $^

$(TESTBIN): tests/test_vars.c $(LIB) include/cbash_vars.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) tests/test_vars.c -L$(BUILD) -lcbashvars -o $@

$(AGENT): agent/agent.c $(LIB) include/cbash_vars.h include/cbash_rpc.h \
		$(CDSM_DIR)/include/libcdsm.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(CDSM_INC) agent/agent.c \
		-L$(BUILD) -lcbashvars $(CDSM_LIBS) -o $@

check: $(TESTBIN)
	./$(TESTBIN)

$(BUILTIN): builtin/sharedvars.c $(LIB) include/cbash_client.h include/cbash_rpc.h \
		include/cbash_vars.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(BASH_INC) -fPIC -shared \
		builtin/sharedvars.c -L$(BUILD) -lcbashvars -o $@

check-agent: $(AGENT) tests/test_agent.py
	python3 tests/test_agent.py ./$(AGENT)

check-builtin: $(AGENT) $(BUILTIN) tests/test_builtin.sh
	bash tests/test_builtin.sh ./$(AGENT) $(abspath $(BUILTIN))

check-transport: $(AGENT) $(BUILTIN) tests/test_transport.py tests/test_agent.py
	python3 tests/test_transport.py ./$(AGENT) $(abspath $(BUILTIN))

check-socket: $(AGENT) $(BUILTIN) tests/test_socket_activation.sh
	bash tests/test_socket_activation.sh ./$(AGENT) $(abspath $(BUILTIN))

check-all: check check-asan check-agent check-builtin check-socket check-transport

check-asan: | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -g -O1 -fno-omit-frame-pointer \
		-fsanitize=address,undefined tests/test_vars.c libvars/vars.c \
		-o $(BUILD)/test_vars_asan
	ASAN_OPTIONS='detect_leaks=1:abort_on_error=1' \
	UBSAN_OPTIONS='halt_on_error=1:abort_on_error=1' ./$(BUILD)/test_vars_asan

clean:
	rm -rf $(BUILD)
