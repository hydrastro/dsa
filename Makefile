# GNU Make 4.3 groups the Unicode generator outputs into one build step.
ifeq ($(filter grouped-target,$(.FEATURES)),)
$(error GNU Make 4.3 or newer is required)
endif
.DEFAULT_GOAL := all

CC ?= cc
HOSTCC ?= $(CC)
AR ?= ar
INSTALL ?= install
CLANG_FORMAT ?= clang-format
CPPCHECK ?= cppcheck

CFLAGS ?= -std=c89 -Wall -Wextra -Werror -pedantic -pedantic-errors \
          -Waggregate-return -Wbad-function-cast -Wcast-align -Wcast-qual \
          -Wdeclaration-after-statement -Wfloat-equal -Wlogical-op \
          -Wmissing-declarations -Wmissing-include-dirs -Wmissing-prototypes \
          -Wnested-externs -Wpointer-arith -Wredundant-decls -Wsequence-point \
          -Wstrict-prototypes -Wswitch -Wundef -Wunreachable-code \
          -Wwrite-strings -Wconversion -O2 -fPIC
EXAMPLE_CFLAGS ?= -std=c89 -Wall -Wextra -Werror -pedantic-errors \
                  -Wdeclaration-after-statement -O2
GEN_CFLAGS ?= -std=c89 -Wall -Wextra -Werror -pedantic-errors \
              -Wdeclaration-after-statement -O2
LDLIBS ?= -lm
ARFLAGS = rcs
# Expansion arithmetic requires unfused floating-point operations.
FP_STRICT_CFLAGS := -ffp-contract=off

PREFIX ?= /usr/local
INCLUDEDIR ?= $(PREFIX)/include
LIBDIR ?= $(PREFIX)/lib
PKGCONFIGDIR ?= $(LIBDIR)/pkgconfig
PYTHON ?= python3
MODULES ?=
quote_arg = '$(subst ','"'"',$(1))'
ifeq ($(strip $(MODULES)),)
BUILD_DIR ?= build
LIB_SRC := $(sort $(wildcard src/core/*.c src/structures/*.c src/algorithms/*.c))
else
# A partial archive never replaces the system shared library.
BUILD_DIR ?= build/selected
ifneq ($(filter install uninstall check-headers examples check-modules check-exports,$(MAKECMDGOALS)),)
$(error installation, all examples and full-library checks require the complete build)
endif
SELECTED := $(shell $(PYTHON) tools/modules.py select $(call quote_arg,$(MODULES)))
ifneq ($(.SHELLSTATUS),0)
$(error could not select DSA modules)
endif
LIB_SRC := $(addprefix src/,$(addsuffix .c,$(SELECTED)))
endif
FLAGS_DIR := $(BUILD_DIR)/.flags
SINGLE_HEADER := $(BUILD_DIR)/dsa_single.h
LIB_OBJ := $(patsubst src/%.c,$(BUILD_DIR)/obj/%.o,$(LIB_SRC))
PUBLIC_HEADERS := $(sort $(wildcard include/*.h include/dsa/core/*.h \
                    include/dsa/structures/*.h include/dsa/algorithms/*.h))
FORMAT_SRC := $(LIB_SRC) $(PUBLIC_HEADERS) $(wildcard src/core/*.h src/structures/*.h tools/*.c examples/*.c)
GEN_DIR := $(BUILD_DIR)/generated
GEN_C := $(GEN_DIR)/unicode_tables.c
GEN_H := $(GEN_DIR)/unicode_tables.h
GEN_OBJ := $(BUILD_DIR)/obj/unicode_tables.o
GEN_BIN := $(BUILD_DIR)/tools/gen_ucd
INCLUDES := -Iinclude -Isrc -I$(GEN_DIR)
LIB_STATIC := $(BUILD_DIR)/libdsa.a
VERSION_HEADER := include/dsa/core/version.h
DSA_VERSION := $(shell awk '$$2 == "DSA_VERSION_STRING" {gsub(/"/, "", $$3); print $$3}' $(VERSION_HEADER))
DSA_ABI := $(shell awk '$$2 == "DSA_ABI_VERSION" {print $$3}' $(VERSION_HEADER))
ifeq ($(strip $(DSA_ABI)),)
$(error missing DSA_ABI_VERSION in $(VERSION_HEADER))
endif
ifeq ($(strip $(DSA_VERSION)),)
$(error missing DSA_VERSION_STRING in $(VERSION_HEADER))
endif
LIB_SHARED := $(BUILD_DIR)/libdsa.so
LIB_SONAME := libdsa.so.$(DSA_ABI)
SONAME_FLAGS ?= -Wl,-soname,$(LIB_SONAME)
EXPORT_MAP := $(BUILD_DIR)/exports.map
EXPORT_FLAGS ?= -Wl,--version-script,$(EXPORT_MAP)
# This standalone subset has no Unicode generator or on-disk formats.
LIB_SUCCINCT := $(BUILD_DIR)/libdsa-succinct.a
SUCCINCT_CORE := allocators buddy_allocator checked context diagnostic error platform status version
SUCCINCT_ALGO := bits crc32c
SUCCINCT_STRUCTURES := bitset bitvector bp_tree dfuds elias_fano louds \
                       packed_array rank_select wavelet_matrix wavelet_tree
SUCCINCT_OBJ := $(addprefix $(BUILD_DIR)/obj/core/,$(addsuffix .o,$(SUCCINCT_CORE))) \
                $(addprefix $(BUILD_DIR)/obj/algorithms/,$(addsuffix .o,$(SUCCINCT_ALGO))) \
                $(addprefix $(BUILD_DIR)/obj/structures/,$(addsuffix .o,$(SUCCINCT_STRUCTURES)))
SUCCINCT_EXAMPLES := frame_checksum sparse_wavelet succinct_structures succinct_trees

# Separate objects let an application build hosted and heap-free archives
# together. The embedded target runs no target executable during the build.
LIB_EMBEDDED := $(BUILD_DIR)/libdsa-embedded.a
EMBEDDED_CORE := $(SUCCINCT_CORE) diagnostic_log executor iter result schema stage
EMBEDDED_ALGO := $(SUCCINCT_ALGO) combinatorics elem hash numeric \
                 parallel_sim scan sequence
EMBEDDED_STRUCTURES := $(SUCCINCT_STRUCTURES) aho_corasick array_deque \
                       circular_buffer deque dlist fenwick_tree list queue \
                       ring_list rrb_vector segment_tree stack vec \
                       ab_tree coalesced_map cuckoo_map extendible_hash \
                       fusion_tree iblt linear_hash_map map_iface open_map \
                       ordered_iface rh_map swiss_map xfast_trie yfast_trie \
                       finger_tree persistent_hamt persistent_rbt \
                       persistent_trie persistent_vector binomial_heap \
                       fibonacci_heap hollow_heap meldable_heap min_max_heap \
                       pairing_heap pq_iface rank_pairing_heap shadow_heap \
                       strict_fibonacci_heap timer_wheel
EMBEDDED_OBJ := $(addprefix $(BUILD_DIR)/embedded/obj/core/,$(addsuffix .o,$(EMBEDDED_CORE))) \
                $(addprefix $(BUILD_DIR)/embedded/obj/algorithms/,$(addsuffix .o,$(EMBEDDED_ALGO))) \
                $(addprefix $(BUILD_DIR)/embedded/obj/structures/,$(addsuffix .o,$(EMBEDDED_STRUCTURES)))
EMBEDDED_CFLAGS ?= $(filter-out -O% -fPIC,$(CFLAGS)) -Os -ffreestanding \
                   -ffunction-sections -fdata-sections
EMBEDDED_CPPFLAGS ?= -DDS_BITS_PORTABLE -DDS_CRC32_SMALL -DDS_CRC32C_SMALL
EMBEDDED_EXAMPLES := frame_checksum sparse_wavelet sensor_window signal_bands \
                     meld_queues persistent_trie versioned_limits \
                     stream_totals scan_workspace

EXAMPLE_SRC := $(sort $(wildcard examples/*.c))
EXAMPLE_BIN := $(patsubst examples/%.c,$(BUILD_DIR)/examples/%,$(EXAMPLE_SRC))
UCD_FILES := data/UnicodeData.txt data/CaseFolding.txt \
             data/CompositionExclusions.txt data/GraphemeBreakProperty.txt \
             data/emoji-data.txt data/DerivedCoreProperties.txt

.PHONY: all static examples succinct succinct-examples embedded embedded-examples \
        unicode-data install uninstall clean check-headers \
        check-noinline check-o3 format format-check lint \
        modules single-header check-modules check-exports
ifeq ($(strip $(MODULES)),)
all: $(LIB_STATIC) $(LIB_SHARED)
else
all: $(LIB_STATIC) single-header
endif
modules:
	@printf '%s\n' $(patsubst src/%.c,%,$(LIB_SRC))
single-header: $(SINGLE_HEADER)
$(SINGLE_HEADER): $(PUBLIC_HEADERS) tools/modules.py tools/modules.txt $(FLAGS_DIR)/sources
	$(PYTHON) tools/modules.py header "$@" $(call quote_arg,$(MODULES))
check-modules: static
	$(PYTHON) tools/modules.py check "$(BUILD_DIR)"
static: $(LIB_STATIC)
embedded: $(LIB_EMBEDDED)
embedded-examples: $(addprefix $(BUILD_DIR)/embedded/,$(EMBEDDED_EXAMPLES))
examples: $(EXAMPLE_BIN)
succinct: $(LIB_SUCCINCT)
succinct-examples: $(addprefix $(BUILD_DIR)/succinct/,$(SUCCINCT_EXAMPLES))
unicode-data: $(GEN_C) $(GEN_H)

# Changing a compiler option need not change a source file. Update each
# group's timestamp only when its settings change. Quote apostrophes too,
# so a definition such as -DNAME='"a b"' is recorded verbatim.
FLAGS := $(addprefix $(FLAGS_DIR)/,generator hosted embedded archive sources link examples)
$(FLAGS_DIR)/generator: private settings := $(HOSTCC) $(GEN_CFLAGS)
$(FLAGS_DIR)/hosted: private settings := $(CC) $(CPPFLAGS) $(CFLAGS) $(FP_STRICT_CFLAGS)
$(FLAGS_DIR)/embedded: private settings := $(CC) $(CPPFLAGS) $(EMBEDDED_CPPFLAGS) $(EMBEDDED_CFLAGS)
$(FLAGS_DIR)/archive: private settings := $(AR) $(ARFLAGS)
$(FLAGS_DIR)/sources: private settings := $(LIB_SRC)
$(FLAGS_DIR)/link: private settings := $(LDFLAGS) $(SONAME_FLAGS) $(EXPORT_FLAGS) $(LDLIBS)
$(FLAGS_DIR)/examples: private settings := $(EXAMPLE_CFLAGS) $(LDFLAGS) $(LDLIBS)
.PHONY: FORCE
FORCE:
$(FLAGS): FORCE
	@mkdir -p $(@D)
	@set -e; temp="$@.$$$$"; \
	  printf '%s\n' $(call quote_arg,$(settings)) > "$$temp"; \
	  if cmp -s "$$temp" "$@"; then rm -f "$$temp"; else mv -f "$$temp" "$@"; fi

$(GEN_BIN): tools/gen_ucd.c Makefile $(FLAGS_DIR)/generator
	@mkdir -p $(@D)
	$(HOSTCC) $(GEN_CFLAGS) -o $@ $<

# Unicode inputs are part of the source tree; builds need no download.
$(GEN_C) $(GEN_H) &: $(GEN_BIN) $(UCD_FILES)
	@mkdir -p $(GEN_DIR)
	$(GEN_BIN) --unicode-data data/UnicodeData.txt \
	  --case-folding data/CaseFolding.txt \
	  --comp-excl data/CompositionExclusions.txt \
	  --gb-prop data/GraphemeBreakProperty.txt \
	  --emoji-data data/emoji-data.txt \
	  --derived-core data/DerivedCoreProperties.txt \
	  --out-c $(GEN_C) --out-h $(GEN_H)

$(GEN_DIR):
	@mkdir -p $@

$(BUILD_DIR)/obj/%.o: src/%.c Makefile $(FLAGS_DIR)/hosted | $(GEN_DIR)
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(INCLUDES) -MMD -MP -c -o $@ $<

$(BUILD_DIR)/obj/structures/unicode_runtime.o: $(GEN_H)
$(BUILD_DIR)/obj/algorithms/robust_predicates.o: override CFLAGS += $(FP_STRICT_CFLAGS)

ifneq ($(filter src/structures/unicode_runtime.c,$(LIB_SRC)),)
$(GEN_OBJ): $(GEN_C) $(GEN_H) Makefile $(FLAGS_DIR)/hosted
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(INCLUDES) -MMD -MP -c -o $@ $(GEN_C)
else
GEN_OBJ :=
endif

$(BUILD_DIR)/embedded/obj/%.o: src/%.c Makefile $(FLAGS_DIR)/embedded
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(EMBEDDED_CPPFLAGS) -DDS_NO_DEFAULT_HEAP \
	  $(EMBEDDED_CFLAGS) -Iinclude -Isrc -MMD -MP -c -o $@ $<

-include $(LIB_OBJ:.o=.d) $(GEN_OBJ:.o=.d) $(EMBEDDED_OBJ:.o=.d)

$(LIB_STATIC): $(LIB_OBJ) $(GEN_OBJ) Makefile $(FLAGS_DIR)/archive $(FLAGS_DIR)/sources
	@rm -f $@
	$(AR) $(ARFLAGS) $@ $(LIB_OBJ) $(GEN_OBJ)

$(LIB_EMBEDDED): $(EMBEDDED_OBJ) Makefile $(FLAGS_DIR)/archive
	@rm -f $@
	$(AR) $(ARFLAGS) $@ $(EMBEDDED_OBJ)

$(BUILD_DIR)/embedded/%: examples/%.c $(LIB_EMBEDDED) Makefile $(FLAGS_DIR)/examples
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(EMBEDDED_CPPFLAGS) $(EXAMPLE_CFLAGS) -Iinclude \
	  $(LDFLAGS) -o $@ $< $(LIB_EMBEDDED)

$(LIB_SUCCINCT): $(SUCCINCT_OBJ) Makefile $(FLAGS_DIR)/archive
	@rm -f $@
	$(AR) $(ARFLAGS) $@ $(SUCCINCT_OBJ)

$(BUILD_DIR)/succinct/%: examples/%.c $(LIB_SUCCINCT) Makefile $(FLAGS_DIR)/examples
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(EXAMPLE_CFLAGS) -Iinclude $(LDFLAGS) -o $@ $< $(LIB_SUCCINCT) $(LDLIBS)

ifeq ($(strip $(MODULES)),)
$(EXPORT_MAP): tools/exports.txt Makefile
	@mkdir -p $(@D)
	@awk 'BEGIN {print "{ global:"} {print "  " $$1 ";"} END {print "local: *; };"}' $< > $@

check-exports: $(LIB_SHARED)
	$(PYTHON) tools/exports.py check "$(LIB_SHARED)"

$(BUILD_DIR)/$(LIB_SONAME): $(LIB_OBJ) $(GEN_OBJ) Makefile $(EXPORT_MAP) $(VERSION_HEADER) \
                         $(FLAGS_DIR)/link $(FLAGS_DIR)/sources
	$(CC) $(CFLAGS) $(LDFLAGS) -shared $(SONAME_FLAGS) $(EXPORT_FLAGS) -o $@ $(LIB_OBJ) $(GEN_OBJ) $(LDLIBS)

$(LIB_SHARED): $(BUILD_DIR)/$(LIB_SONAME)
	ln -sfn $(LIB_SONAME) $@
endif

$(BUILD_DIR)/examples/%: examples/%.c $(LIB_STATIC) Makefile $(FLAGS_DIR)/examples
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(EXAMPLE_CFLAGS) -Iinclude $(LDFLAGS) -o $@ $< $(LIB_STATIC) $(LDLIBS)

# Keep the C boolean representation consistent in installed consumers.
BOOL_CPPFLAGS := $(filter -DDS_NO_STDBOOL -DDS_NO_STDBOOL=%,$(CPPFLAGS))
CMAKE_DIR := $(LIBDIR)/cmake/dsa
ifeq ($(abspath $(INCLUDEDIR)),$(abspath $(LIBDIR)/../include))
CMAKE_INCLUDE := $${CMAKE_CURRENT_LIST_DIR}/../../../include
else
CMAKE_INCLUDE := $(abspath $(INCLUDEDIR))
endif
install: all
	@set -e; for h in $(PUBLIC_HEADERS); do \
	  target=$(DESTDIR)$(INCLUDEDIR)/$${h#include/}; \
	  $(INSTALL) -d "$${target%/*}"; \
	  $(INSTALL) -m 0644 "$$h" "$$target"; \
	done
	$(INSTALL) -d $(DESTDIR)$(LIBDIR) $(DESTDIR)$(PKGCONFIGDIR) $(DESTDIR)$(CMAKE_DIR)
	$(INSTALL) -m 0644 $(LIB_STATIC) $(DESTDIR)$(LIBDIR)/libdsa.a
	$(INSTALL) -m 0755 $(BUILD_DIR)/$(LIB_SONAME) $(DESTDIR)$(LIBDIR)/$(LIB_SONAME)
	ln -sfn $(LIB_SONAME) $(DESTDIR)$(LIBDIR)/libdsa.so
	printf 'prefix=%s\nincludedir=%s\nlibdir=%s\n\nName: dsa\nDescription: Data structures and algorithms in C\nVersion: %s\nCflags: -I$${includedir}%s\nLibs: -L$${libdir} -ldsa\nLibs.private: -lm\n' '$(PREFIX)' '$(INCLUDEDIR)' '$(LIBDIR)' '$(DSA_VERSION)' '$(if $(BOOL_CPPFLAGS), $(BOOL_CPPFLAGS))' > $(DESTDIR)$(PKGCONFIGDIR)/dsa.pc

	printf '%s\n' 'if(NOT TARGET dsa::dsa)' \
	  '  add_library(dsa::dsa STATIC IMPORTED)' \
	  '  set_target_properties(dsa::dsa PROPERTIES' \
	  '    IMPORTED_LOCATION "$${CMAKE_CURRENT_LIST_DIR}/../../libdsa.a"' \
	  '    INTERFACE_INCLUDE_DIRECTORIES "$(CMAKE_INCLUDE)"' \
	  '    INTERFACE_COMPILE_DEFINITIONS "$(if $(BOOL_CPPFLAGS),DS_NO_STDBOOL)"' \
	  '    INTERFACE_LINK_LIBRARIES "m")' 'endif()' \
	  > $(DESTDIR)$(CMAKE_DIR)/dsaConfig.cmake

uninstall:
	rm -f $(DESTDIR)$(CMAKE_DIR)/dsaConfig.cmake
	rm -f $(addprefix $(DESTDIR)$(INCLUDEDIR)/,$(PUBLIC_HEADERS:include/%=%))
	-rmdir $(addprefix $(DESTDIR)$(INCLUDEDIR)/dsa/,core structures algorithms) $(DESTDIR)$(INCLUDEDIR)/dsa 2>/dev/null
	rm -f $(DESTDIR)$(LIBDIR)/libdsa.a $(DESTDIR)$(LIBDIR)/libdsa.so $(DESTDIR)$(LIBDIR)/$(LIB_SONAME) $(DESTDIR)$(PKGCONFIGDIR)/dsa.pc

# Compile the installed headers exactly as an application includes them.
HDR_CHECK_DIR := $(BUILD_DIR)/header-check
check-headers: all
	@mkdir -p $(HDR_CHECK_DIR)
	@$(MAKE) --no-print-directory install DESTDIR=$(abspath $(HDR_CHECK_DIR)) PREFIX=/usr >/dev/null
	@set -e; for h in $(PUBLIC_HEADERS:include/%=%); do \
	  printf '#include <%s>\nint main(void) { return 0; }\n' "$$h" > $(HDR_CHECK_DIR)/header.c; \
	  $(CC) -std=c89 -pedantic-errors -Wall -Wextra -Werror \
	    -I$(HDR_CHECK_DIR)/usr/include $(CPPFLAGS) -c $(HDR_CHECK_DIR)/header.c -o $(HDR_CHECK_DIR)/header.o; \
	done
	@echo 'Every installed header compiles on its own.'

check-noinline check-o3: all
	@set -e; opt=-O0; [ '$@' != check-o3 ] || opt=-O3; \
	for src in $(LIB_SRC); do \
	  $(CC) $(CPPFLAGS) $(filter-out -O%,$(CFLAGS)) $$opt $(FP_STRICT_CFLAGS) $(INCLUDES) \
	    -c $$src -o $(BUILD_DIR)/$@.o; \
	done; rm -f $(BUILD_DIR)/$@.o
	@echo 'Every library source compiles with $@.'

format:
	$(CLANG_FORMAT) -i $(FORMAT_SRC)

format-check:
	$(CLANG_FORMAT) --dry-run --Werror $(FORMAT_SRC)

lint: $(GEN_H)
	$(CPPCHECK) --std=c89 --enable=warning,performance,portability \
	  --error-exitcode=1 --quiet --inline-suppr \
	  --suppress=missingIncludeSystem --suppress=unusedFunction \
	  $(INCLUDES) $(LIB_SRC)

clean:
	rm -rf $(BUILD_DIR)
