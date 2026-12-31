CC      ?= cc
AR      ?= ar
CFLAGS  ?= -O2 -g
CPPFLAGS += -Iinclude
WARN    := -std=c11 -Wall -Wextra -Werror

BUILD   := build
LIB     := $(BUILD)/libcbashvars.a
OBJS    := $(BUILD)/vars.o $(BUILD)/client.o
TESTBIN := $(BUILD)/test_vars
CLIENTBIN := $(BUILD)/test_client
AGENT   := $(BUILD)/cdsm-agent
BUILTIN := $(BUILD)/sharedvars.so
BASH_INC := -I/usr/include/bash -I/usr/include/bash/include -I/usr/include/bash/builtins
CDSM_DIR ?= ../libcdsm
CDSM_INC := -I$(CDSM_DIR)/include
CDSM_LIBDIR := $(abspath $(CDSM_DIR)/build/src/.libs)
# En RPM, CDSM_RPATH= vide : le binaire doit trouver libcdsm dans /usr/lib64.
CDSM_RPATH ?= $(CDSM_LIBDIR)
ifneq ($(strip $(CDSM_RPATH)),)
CDSM_RPATH_FLAG := -Wl,-rpath,$(CDSM_RPATH)
else
CDSM_RPATH_FLAG :=
endif
CDSM_LIBS := -L$(CDSM_LIBDIR) -lcdsm $(CDSM_RPATH_FLAG) \
	$(LDFLAGS) -lssl -lcrypto -lz -lpthread

PREFIX   ?= /usr/local
BINDIR   ?= $(PREFIX)/bin
LIBDIR   ?= $(PREFIX)/lib
DATADIR  ?= $(PREFIX)/share
SYSTEMD_UNIT_DIR ?= /etc/systemd/system
DESTDIR  ?=

.PHONY: all check check-client check-all check-m4 check-asan-m4 check-asan check-asan-agent check-auth \
	check-agent check-transport check-socket install install-cbash install-systemd clean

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

$(CLIENTBIN): tests/test_client.c $(LIB) include/cbash_client.h include/cbash_rpc.h \
		include/cbash_vars.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) tests/test_client.c -L$(BUILD) -lcbashvars \
		-o $@ -lpthread

$(AGENT): agent/agent.c $(LIB) include/cbash_vars.h include/cbash_rpc.h \
		$(CDSM_DIR)/include/libcdsm.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(CDSM_INC) agent/agent.c \
		-L$(BUILD) -lcbashvars $(CDSM_LIBS) -o $@

check: $(TESTBIN)
	./$(TESTBIN)

check-client: $(CLIENTBIN)
	./$(CLIENTBIN)

$(BUILTIN): builtin/sharedvars.c $(LIB) include/cbash_client.h include/cbash_rpc.h \
		include/cbash_vars.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(BASH_INC) -fPIC -shared \
		builtin/sharedvars.c -L$(BUILD) -lcbashvars -o $@

check-agent: $(AGENT) tests/test_agent.py
	python3 tests/test_agent.py ./$(AGENT)

check-transport: $(AGENT) tests/test_transport.py tests/test_agent.py
	python3 tests/test_transport.py ./$(AGENT)

check-socket: $(AGENT) tests/test_socket_activation.sh
	bash tests/test_socket_activation.sh ./$(AGENT)

check-auth: $(AGENT) tests/test_auth.py
	python3 tests/test_auth.py ./$(AGENT)

check-m4: $(AGENT) tests/test_m4_patch.sh
	@if [ -z "$(M4_BASH)" ] || [ -z "$(M4_SHAREDVARS)" ]; then \
		echo "check-m4: SKIP (M4_BASH=... M4_SHAREDVARS=... requis)"; \
	else \
		bash tests/test_m4_patch.sh "$(M4_BASH)" "$(M4_SHAREDVARS)" ./$(AGENT); \
	fi

check-asan-m4: $(AGENT) tests/test_m4_patch.sh
	@if [ -z "$(M4_BASH)" ] || [ -z "$(M4_SHAREDVARS_ASAN)" ]; then \
		echo "check-asan-m4: SKIP (M4_BASH=... M4_SHAREDVARS_ASAN=... requis)"; \
	else \
		LD_PRELOAD="$(shell $(CC) -print-file-name=libasan.so.8)" \
		ASAN_OPTIONS='detect_leaks=0:abort_on_error=1' \
		UBSAN_OPTIONS='halt_on_error=1:abort_on_error=1' \
		bash tests/test_m4_patch.sh "$(M4_BASH)" "$(M4_SHAREDVARS_ASAN)" ./$(AGENT); \
	fi

check-all: check check-client check-asan check-agent check-socket check-transport check-auth

install: all
	install -D -m 0755 $(AGENT) $(DESTDIR)$(BINDIR)/cdsm-agent
	install -D -m 0755 $(BUILTIN) $(DESTDIR)$(LIBDIR)/cbash/sharedvars.so
	install -D -m 0644 packaging/cbash-completion.bash \
		$(DESTDIR)$(DATADIR)/bash-completion/completions/cbash
	install -D -m 0644 packaging/cbash.env.example $(DESTDIR)$(DATADIR)/cbash/cbash.env.example

install-cbash:
	@if [ -z "$(M4_CBASH)" ] || [ -z "$(M4_SHAREDVARS)" ]; then \
		echo "install-cbash: M4_CBASH=... M4_SHAREDVARS=... requis (sh bash/build_patched.sh)" >&2; \
		exit 1; \
	fi
	install -D -m 0755 $(M4_CBASH) $(DESTDIR)$(BINDIR)/cbash
	install -D -m 0755 $(M4_SHAREDVARS) $(DESTDIR)$(LIBDIR)/cbash/sharedvars.so

install-systemd:
	install -D -m 0644 packaging/cbash-agent@.socket \
		$(DESTDIR)$(SYSTEMD_UNIT_DIR)/cbash-agent@.socket
	install -D -m 0644 packaging/cbash-agent@.service \
		$(DESTDIR)$(SYSTEMD_UNIT_DIR)/cbash-agent@.service

check-asan: | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -g -O1 -fno-omit-frame-pointer \
		-fsanitize=address,undefined tests/test_vars.c libvars/vars.c \
		-o $(BUILD)/test_vars_asan
	ASAN_OPTIONS='detect_leaks=1:abort_on_error=1' \
	UBSAN_OPTIONS='halt_on_error=1:abort_on_error=1' ./$(BUILD)/test_vars_asan

check-asan-agent: | $(BUILD)
	$(CC) $(CPPFLAGS) $(CDSM_INC) $(CFLAGS) $(WARN) -g -O1 -fno-omit-frame-pointer \
		-fsanitize=address,undefined libvars/vars.c libvars/client.c agent/agent.c \
		$(CDSM_LIBS) -o $(BUILD)/cdsm-agent-asan
	ASAN_OPTIONS='detect_leaks=1:abort_on_error=1' \
	UBSAN_OPTIONS='halt_on_error=1:abort_on_error=1' \
		python3 tests/test_agent.py ./$(BUILD)/cdsm-agent-asan
	ASAN_OPTIONS='detect_leaks=1:abort_on_error=1' \
	UBSAN_OPTIONS='halt_on_error=1:abort_on_error=1' \
		python3 tests/test_transport.py ./$(BUILD)/cdsm-agent-asan

clean:
	rm -rf $(BUILD)
