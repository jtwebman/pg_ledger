MODULE_big = pg_ledger
OBJS = src/ledger_handler.o src/ledger_scan.o src/ledger_tuple.o src/ledger_ddl.o src/ledger_persist.o src/ledger_region.o src/ledger_undo.o

EXTENSION = pg_ledger
DATA = sql/pg_ledger--0.1.sql

REGRESS = 00_setup 01_insert_select 02_smoke 03_insert_select 04_update_delete
REGRESS_OPTS = --inputdir=test

PG_CPPFLAGS = -I$(srcdir)/src
PG_CFLAGS = -Wall -Werror -Wmissing-prototypes

PG_CONFIG ?= pg_config
PGXS := $(shell $(PG_CONFIG) --pgxs)
include $(PGXS)

# Source files for analysis targets
SRCS = $(wildcard src/ledger*.c)
HDRS = $(wildcard src/ledger*.h)

# ----------------------------------------------------------------
# Formatting: pgindent (PostgreSQL's official formatter)
# ----------------------------------------------------------------

PGINDENT ?= pgindent
PG_BSD_INDENT ?= pg_bsd_indent
TYPEDEFS = $(srcdir)/scripts/typedefs.list

.PHONY: format format-check

format:
	$(PGINDENT) --typedefs=$(TYPEDEFS) --indent=$(PG_BSD_INDENT) src/

format-check:
	@$(PGINDENT) --typedefs=$(TYPEDEFS) --indent=$(PG_BSD_INDENT) --check src/ || \
		(echo "Formatting differences found. Run 'make format' to auto-fix." && exit 1)

# ----------------------------------------------------------------
# Static analysis: clang-tidy
# ----------------------------------------------------------------

.PHONY: tidy

tidy:
	clang-tidy $(SRCS) -- $(PG_CPPFLAGS) $(CPPFLAGS) \
		-I$(shell $(PG_CONFIG) --includedir-server) \
		-I$(shell $(PG_CONFIG) --includedir) \
		-D_GNU_SOURCE

# ----------------------------------------------------------------
# Static analysis: cppcheck
# ----------------------------------------------------------------

.PHONY: cppcheck cppcheck-style

cppcheck:
	cppcheck --enable=warning,performance,portability \
		--suppress=missingIncludeSystem \
		--suppress=toomanyconfigs \
		--suppress=normalCheckLevelMaxBranches \
		--suppress='*:/usr/include/*' \
		--error-exitcode=1 \
		--inline-suppr \
		--check-level=exhaustive \
		-I src \
		-I $(shell $(PG_CONFIG) --includedir-server) \
		$(SRCS)

# Also run style checks (non-blocking, informational)
cppcheck-style:
	cppcheck --enable=warning,style,performance,portability \
		--suppress=missingIncludeSystem \
		--suppress=constParameterCallback \
		--suppress=constParameterPointer \
		--suppress=normalCheckLevelMaxBranches \
		--suppress=toomanyconfigs \
		--suppress=variableScope \
		--suppress='*:/usr/include/*' \
		--inline-suppr \
		-I src \
		-I $(shell $(PG_CONFIG) --includedir-server) \
		$(SRCS)

# ----------------------------------------------------------------
# Static analysis: Clang Static Analyzer (scan-build)
# ----------------------------------------------------------------

.PHONY: scan-build

scan-build:
	scan-build --status-bugs \
		make PG_CONFIG=$(PG_CONFIG) clean all

# ----------------------------------------------------------------
# Sanitizer builds (AddressSanitizer + UndefinedBehaviorSanitizer)
#
# Usage:
#   make asan          — build with ASan + UBSan
#   make asan-install  — install sanitized build into PG
#
# Then restart PG and run tests. ASan will report errors to stderr.
# Set ASAN_OPTIONS=detect_leaks=0 since PG uses its own allocator.
# ----------------------------------------------------------------

.PHONY: asan asan-install

SANITIZE_FLAGS = -fsanitize=address,undefined -fno-omit-frame-pointer -g -O1

asan: PG_CFLAGS += $(SANITIZE_FLAGS)
asan: SHLIB_LINK += -fsanitize=address,undefined
asan: clean all

asan-install: PG_CFLAGS += $(SANITIZE_FLAGS)
asan-install: SHLIB_LINK += -fsanitize=address,undefined
asan-install: clean all install

# ----------------------------------------------------------------
# Run all checks
# ----------------------------------------------------------------

.PHONY: check-all

check-all: cppcheck tidy
	@echo "All static checks passed."
