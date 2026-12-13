# rayforce-pg
#
#   make deps    fetch and build the pinned dependencies
#   make rayforce-pg   build the service into build/
#   make test    build and run the unit tests
#   make e2e     run psql, and clients written by hand, against the service and a rayforce server
#   make diff    compare answers with a real PostgreSQL (PG_BIN=its bin directory)
#   make drivers run real drivers against the service (PYTHON=the python to use)
#   make coverage run every test and tell how much of the code they ran (COVERAGE_MIN=percent of lines)
#   make fuzz    fuzz the message reader and the translator (FUZZ_CC=a clang with libFuzzer)
#   make clean   remove build output (keeps deps/)
#   make distclean
#
#   RAYFORCE_LOCAL_PATH=/path/to/core make deps   use a local core checkout

RAYFORCE_GITHUB     ?= https://github.com/RayforceDB/rayforce.git
RAYFORCE_REF        ?= v3.5.0
RAYFORCE_LOCAL_PATH ?=
PG_QUERY_GITHUB     ?= https://github.com/pganalyze/libpg_query.git
PG_QUERY_REF        ?= 17-6.2.5

UNAME_S  := $(shell uname -s)
CORE     := deps/rayforce
PG_QUERY := deps/libpg_query
CORE_LIB := $(CORE)/librayforce.a
PGQ_LIB  := $(PG_QUERY)/libpg_query.a

CC     ?= cc
CFLAGS ?= -O2
FLAGS   = $(CFLAGS) -std=c17 -Wall -Wextra -Werror -Ilib -I$(CORE)/include -I$(PG_QUERY) -I$(PG_QUERY)/vendor
LIBS    = -lm
# The service alone needs OpenSSL, for TLS.
SSL_CFLAGS ?= $(shell pkg-config --cflags openssl 2>/dev/null)
SSL_LIBS   ?= $(shell pkg-config --libs openssl 2>/dev/null || echo -lssl -lcrypto)
ifeq ($(UNAME_S),Linux)
  LIBS += -lpthread
endif

deps: $(CORE_LIB) $(PGQ_LIB)

$(CORE_LIB):
	@rm -rf $(CORE) && mkdir -p deps
	@if [ -n "$(RAYFORCE_LOCAL_PATH)" ]; then \
		rsync -a --exclude='.git' --exclude='*.o' --exclude='*.a' \
			"$(RAYFORCE_LOCAL_PATH)/" $(CORE)/; \
		$(MAKE) -C $(CORE) lib; \
	else \
		git clone -q --depth 1 --branch $(RAYFORCE_REF) $(RAYFORCE_GITHUB) $(CORE) && \
		$(MAKE) -C $(CORE) lib RAY_VERSION=$(RAYFORCE_REF:v%=%); \
	fi

$(PGQ_LIB):
	@rm -rf $(PG_QUERY) && mkdir -p deps
	git clone -q --depth 1 --branch $(PG_QUERY_REF) $(PG_QUERY_GITHUB) $(PG_QUERY)
	$(MAKE) -C $(PG_QUERY) build

# What build/ was built with. A target of build/ depends on one of these
# files, and the file changes when the compiler or a flag does, so that
# `make CFLAGS=...` builds again what an earlier `make` left there.
# It waits a second first: a make that tells times to the second would
# not see the file as newer than what was built in the second before.
STAMP      = build/.built-with
FUZZ_STAMP = build/.fuzzed-with

$(STAMP):      WITH = $(CC) $(FLAGS) $(SSL_CFLAGS) $(LIBS) $(SSL_LIBS)
$(FUZZ_STAMP): WITH = $(FUZZ_CC) $(FUZZ_FLAGS) $(FLAGS) $(LIBS)

$(STAMP) $(FUZZ_STAMP): FORCE
	@mkdir -p build
	@echo '$(WITH)' | cmp -s - $@ || { sleep 1; echo '$(WITH)' > $@; }

FORCE:

LIB_SRCS = lib/rpg_wire.c lib/rpg_types.c lib/rpg_sql.c lib/rpg_catalog.c
LIB_HDRS = lib/rpg_wire.h lib/rpg_types.h lib/rpg_sql.h lib/rpg_catalog.h

rayforce-pg: build/rayforce-pg

build/rayforce-pg: server/main.c $(LIB_SRCS) $(LIB_HDRS) $(CORE_LIB) $(PGQ_LIB) $(STAMP)
	@mkdir -p build
	$(CC) $(FLAGS) $(SSL_CFLAGS) -o $@ server/main.c $(LIB_SRCS) $(CORE_LIB) $(PGQ_LIB) $(LIBS) $(SSL_LIBS)

build/smoke: test/smoke.c $(CORE_LIB) $(PGQ_LIB) $(STAMP)
	@mkdir -p build
	$(CC) $(FLAGS) -o $@ test/smoke.c $(CORE_LIB) $(PGQ_LIB) $(LIBS)

build/wire_test: test/wire_test.c lib/rpg_wire.c lib/rpg_wire.h $(STAMP)
	@mkdir -p build
	$(CC) $(FLAGS) -o $@ test/wire_test.c lib/rpg_wire.c

build/types_test: test/types_test.c lib/rpg_types.c lib/rpg_types.h lib/rpg_wire.c lib/rpg_wire.h $(CORE_LIB) $(STAMP)
	@mkdir -p build
	$(CC) $(FLAGS) -o $@ test/types_test.c lib/rpg_types.c lib/rpg_wire.c $(CORE_LIB) $(LIBS)

build/sql_test: test/sql_test.c lib/rpg_sql.c lib/rpg_sql.h lib/rpg_wire.c lib/rpg_wire.h $(CORE_LIB) $(PGQ_LIB) $(STAMP)
	@mkdir -p build
	$(CC) $(FLAGS) -o $@ test/sql_test.c lib/rpg_sql.c lib/rpg_wire.c $(CORE_LIB) $(PGQ_LIB) $(LIBS)

build/catalog_test: test/catalog_test.c $(LIB_SRCS) $(LIB_HDRS) $(CORE_LIB) $(PGQ_LIB) $(STAMP)
	@mkdir -p build
	$(CC) $(FLAGS) -o $@ test/catalog_test.c $(LIB_SRCS) $(CORE_LIB) $(PGQ_LIB) $(LIBS)

test: build/smoke build/wire_test build/types_test build/sql_test build/catalog_test
	./build/smoke
	./build/wire_test
	./build/types_test
	./build/sql_test
	./build/catalog_test

$(CORE)/rayforce: $(CORE_LIB)
	$(MAKE) -C $(CORE) release $(if $(RAYFORCE_LOCAL_PATH),,RAY_VERSION=$(RAYFORCE_REF:v%=%))

e2e: build/rayforce-pg $(CORE)/rayforce
	./test/e2e.sh $(CORE)/rayforce build/rayforce-pg
	python3 test/service_test.py $(CORE)/rayforce build/rayforce-pg

diff: build/rayforce-pg $(CORE)/rayforce
	./test/diff.sh $(CORE)/rayforce build/rayforce-pg

JDBC_VERSION ?= 42.7.4
JDBC_JAR ?= deps/postgresql-$(JDBC_VERSION).jar

deps/postgresql-$(JDBC_VERSION).jar:
	mkdir -p deps
	curl -fsSL --retry 5 -o $@ https://repo1.maven.org/maven2/org/postgresql/postgresql/$(JDBC_VERSION)/postgresql-$(JDBC_VERSION).jar

drivers: build/rayforce-pg $(CORE)/rayforce $(JDBC_JAR)
	JDBC_JAR=$(JDBC_JAR) ./test/drivers.sh $(CORE)/rayforce build/rayforce-pg

# libFuzzer, which Apple's clang has not: FUZZ_CC names one that has.
FUZZ_CC      ?= clang
FUZZ_SECONDS ?= 60
FUZZ_FLAGS    = -O1 -g -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined

build/wire_fuzz: test/fuzz/wire_fuzz.c lib/rpg_wire.c lib/rpg_types.c $(LIB_HDRS) $(CORE_LIB) $(FUZZ_STAMP)
	@mkdir -p build
	$(FUZZ_CC) $(FUZZ_FLAGS) $(filter-out $(CFLAGS),$(FLAGS)) -o $@ test/fuzz/wire_fuzz.c lib/rpg_wire.c lib/rpg_types.c $(CORE_LIB) $(LIBS)

build/sql_fuzz: test/fuzz/sql_fuzz.c $(LIB_SRCS) $(LIB_HDRS) $(CORE_LIB) $(PGQ_LIB) $(FUZZ_STAMP)
	@mkdir -p build
	$(FUZZ_CC) $(FUZZ_FLAGS) $(filter-out $(CFLAGS),$(FLAGS)) -o $@ test/fuzz/sql_fuzz.c $(LIB_SRCS) $(CORE_LIB) $(PGQ_LIB) $(LIBS)

fuzz: build/wire_fuzz build/sql_fuzz
	./test/fuzz.sh $(FUZZ_SECONDS)

# Every test, built to count the lines it runs. The build is its own: what
# was in build/ is removed first, and what is left there counts lines.
COVERAGE_MIN ?= 90

coverage:
	rm -rf build && mkdir -p build/cov
	LLVM_PROFILE_FILE=$(CURDIR)/build/cov/%p-%m.profraw $(MAKE) test e2e diff drivers \
		CC=clang CFLAGS="-O0 -g -fprofile-instr-generate -fcoverage-mapping"
	./test/coverage.sh $(COVERAGE_MIN)

clean:
	rm -rf build

distclean: clean
	rm -rf deps

.PHONY: deps rayforce-pg test e2e diff drivers fuzz coverage clean distclean FORCE
