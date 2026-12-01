# test-suite (run with 'make check')

AM_CPPFLAGS = \
        -I$(top_srcdir)/include
AM_CFLAGS =

AM_TESTS_ENVIRONMENT= \
	TOP_SRCDIR="${top_srcdir}" \
	TOP_BUILDDIR="${top_builddir}" \
	SRCDIR="${srcdir}" \
	BUILDDIR="${builddir}" \
	CC="$(CC)" \
	FOREACH_INCLUDE="${top_srcdir}/include" \
	JQ="@JQ@"

TESTS_ENVIRONMENT= \
	TOP_SRCDIR="${top_srcdir}" \
	TOP_BUILDDIR="${top_builddir}" \
	SRCDIR="${srcdir}" \
	BUILDDIR="${builddir}" \
	CC="$(CC)" \
	FOREACH_INCLUDE="${top_srcdir}/include" \
	JQ="@JQ@"

# TEST_EXTENSIONS = .test

TEST_LOG_COMPILE = $(SHELL)
TEST_LOG_DRIVER = env AM_TAP_AWK='$(AWK)' $(SHELL) $(top_srcdir)/build-aux/tap-driver.sh

TESTS =

# When cross-compiling, we can build the tests but cannot execute them
# since they are compiled for the target architecture
if CROSS_COMPILING
check_PROGRAMS =
else

check_PROGRAMS = libfyaml-test
libfyaml_test_CPPFLAGS = $(AM_CPPFLAGS) -I$(top_srcdir)/test/ \
			 -I$(top_srcdir)/src/valgrind/ \
			 -I$(top_srcdir)/src/check/ \
			 -I$(top_srcdir)/src/lib/ \
			 -I$(top_srcdir)/src/util \
			 -I$(top_srcdir)/src/xxhash \
			 -I$(top_srcdir)/src/allocator \
			 -I$(top_srcdir)/src/generic \
			 -I$(top_srcdir)/src/reflection
libfyaml_test_LDADD = $(AM_LDADD) $(top_builddir)/src/libfyaml.la
libfyaml_test_CFLAGS = $(AM_CFLAGS) @CLANG_BLOCKS_CFLAGS@
libfyaml_test_LDFLAGS = $(AM_LDFLAGS) @CLANG_BLOCKS_LIBS@

# the allocation failure injection needs a linker that wraps malloc,
# which the autotools build does not probe for; the tests that use it
# are compiled out
libfyaml_test_SOURCES = \
	libfyaml-test-alloc-fail.c \
	libfyaml-test-alloc-fail.h \
	libfyaml-test.c \
	libfyaml-test-core.c \
	libfyaml-test-meta.c \
	libfyaml-test-emit.c \
	libfyaml-test-atom-analysis.c \
	libfyaml-test-allocator.c \
	libfyaml-test-durable-arena.c \
	libfyaml-test-fuzzing.c \
	libfyaml-test-emit-bugs.c \
	libfyaml-test-parse-bugs.c

# the private tests require static compilation
# if we're compiling shared only, disable the private parts
if HAVE_STATIC
libfyaml_test_SOURCES += \
	libfyaml-test-private.c \
	libfyaml-test-private-id.c \
	libfyaml-test-private-range.c \
	libfyaml-test-parser.c \
	libfyaml-test-thread.c \
	libfyaml-test-reflection.c
if HAVE_GENERIC
libfyaml_test_SOURCES += \
	libfyaml-test-generic.c \
	libfyaml-test-generic-scalars.c \
	libfyaml-test-generic-binary.c
endif
libfyaml_test_LDFLAGS += -static
endif

TESTS += libfyaml.test

if HAVE_NETWORK
if HAVE_GIT

# normal YAML testsuite
TESTS += testsuite.test

# YAML testsuite JSON generation
if HAVE_JQ
TESTS += testsuite-json.test
endif

# normal JSON testsuite
TESTS += jsontestsuite.test

# normal YAML testsuite using document event stream
TESTS += testsuite-evstream.test

# resolution equivalence
TESTS += testsuite-resolution.test

# generic type system testsuite
if HAVE_GENERIC
TESTS += testsuite-generic.test
endif

testsuite.test: test-suite-data.checkout.timestamp
if HAVE_JQ
testsuite-json.test: test-suite-data.checkout.timestamp
endif
testsuite-evstream.test: test-suite-data.checkout.timestamp
testsuite-resolution.test: test-suite-data.checkout.timestamp
if HAVE_GENERIC
testsuite-generic.test: test-suite-data.checkout.timestamp
endif

test-suite-data.checkout.timestamp:
	@GIT@ clone -q "@TESTSUITEURL@" -- test-suite-data && \
	@GIT@ -C test-suite-data checkout -q --detach @TESTSUITECHECKOUT@ && \
	touch test-suite-data.checkout.timestamp

jsontestsuite.test: json-test-suite-data.checkout.timestamp

json-test-suite-data.checkout.timestamp:
	@GIT@ clone -q "@JSONTESTSUITEURL@" -- json-test-suite-data && \
	@GIT@ -C json-test-suite-data checkout -q --detach @JSONTESTSUITECHECKOUT@ && \
	touch json-test-suite-data.checkout.timestamp

distclean-local:
	@rm -rf test-suite-data test-suite-data.checkout.timestamp
	@rm -rf json-test-suite-data json-test-suite-data.checkout.timestamp

endif
endif

TESTS += testerrors.test

TESTS += testemitter.test
TESTS += testemitter-streaming.test
TESTS += testemitter-restreaming.test
if HAVE_GENERIC
TESTS += testemitter-generic-failsafe.test
TESTS += testemitter-generic.test
TESTS += testemitter-generic-binary.test
TESTS += testemitter-generic-image.test
TESTS += foreach-iter-name.test
endif

if HAVE_REFLECTION_C
TESTS += testreflection.test
endif

if HAVE_CPARSE_BACKEND

# the cparse and round trip tools use private symbols, so they need the
# static library
if HAVE_STATIC
check_PROGRAMS += cparse-tool reflection-backend-dump

cparse_tool_SOURCES = cparse/cparse-tool.c
cparse_tool_CPPFLAGS = $(AM_CPPFLAGS) \
		       -I$(top_srcdir)/src/lib \
		       -I$(top_srcdir)/src/util \
		       -I$(top_srcdir)/src/allocator \
		       -I$(top_srcdir)/src/cparse
cparse_tool_LDADD = $(top_builddir)/src/libfyaml.la
cparse_tool_LDFLAGS = -static

reflection_backend_dump_SOURCES = reflection-backend-dump.c
reflection_backend_dump_CPPFLAGS = $(AM_CPPFLAGS) \
				   -I$(top_srcdir)/src/lib \
				   -I$(top_srcdir)/src/util \
				   -I$(top_srcdir)/src/allocator \
				   -I$(top_srcdir)/src/generic \
				   -I$(top_srcdir)/src/reflection \
				   -I$(top_srcdir)/src/cparse
reflection_backend_dump_LDADD = $(top_builddir)/src/libfyaml.la
reflection_backend_dump_LDFLAGS = -static

# The fuzz run of the cparse input is by hand only: it is not built by "make"
# or "make check". Run "make cparse-fuzz"; FUZZ_ARGS sets the options, for
# example "make cparse-fuzz FUZZ_ARGS='-s 7 -n 200000'".
EXTRA_PROGRAMS = cparse-fuzz-input
cparse_fuzz_input_SOURCES = cparse/fuzz-input.c
cparse_fuzz_input_CPPFLAGS = $(cparse_tool_CPPFLAGS)
cparse_fuzz_input_LDADD = $(top_builddir)/src/libfyaml.la
cparse_fuzz_input_LDFLAGS = -static

.PHONY: cparse-fuzz
cparse-fuzz: cparse-fuzz-input$(EXEEXT)
	./cparse-fuzz-input $(FUZZ_ARGS) $(srcdir)/cparse/decls-*.c \
		$(srcdir)/cparse/comments-*.c $(srcdir)/cparse/pp-macros.c \
		$(srcdir)/cparse/imacros.c

TESTS += testcparse.test testreflection-roundtrip.test

if HAVE_LIBCLANG
check_PROGRAMS += cparse-libclang-dump
cparse_libclang_dump_SOURCES = cparse/libclang-dump.c
cparse_libclang_dump_CPPFLAGS = $(AM_CPPFLAGS) $(LIBCLANG_CPPFLAGS)
cparse_libclang_dump_CFLAGS = $(AM_CFLAGS) $(LIBCLANG_CFLAGS)
cparse_libclang_dump_LDFLAGS = $(LIBCLANG_LDFLAGS)
cparse_libclang_dump_LDADD = $(LIBCLANG_LIBS)
endif
endif
endif

endif # !CROSS_COMPILING

EXTRA_DIST = test-env $(TESTS)

# Add everyting
EXTRA_DIST += \
	emitter-examples/anchors-1.yaml \
	emitter-examples/anchors-2.yaml \
	emitter-examples/anchors-3.yaml \
	emitter-examples/anchors-4.1.yaml \
	emitter-examples/anchors-4.yaml \
	emitter-examples/anchors-on-empty-scalars.yaml \
	emitter-examples/anchors-on-empty-scalars1.yaml \
	emitter-examples/anchors-on-empty-scalars2.yaml \
	emitter-examples/anchors-on-empty-scalars3.yaml \
	emitter-examples/anchors-on-empty-scalars4.yaml \
	emitter-examples/anchors.yaml \
	emitter-examples/array.yaml \
	emitter-examples/binary-escapes.yaml \
	emitter-examples/binary-tagged.yaml \
	emitter-examples/block.yaml \
	emitter-examples/block2.yaml \
	emitter-examples/block3.yaml \
	emitter-examples/block4.yaml \
	emitter-examples/block6.yaml \
	emitter-examples/block7.yaml \
	emitter-examples/blocked.yaml \
	emitter-examples/blockind.yaml \
	emitter-examples/c1.yaml \
	emitter-examples/c10.yaml \
	emitter-examples/c11.yaml \
	emitter-examples/c12.yaml \
	emitter-examples/c13.yaml \
	emitter-examples/c2.yaml \
	emitter-examples/c3.yaml \
	emitter-examples/c4.yaml \
	emitter-examples/c5.yaml \
	emitter-examples/c6.yaml \
	emitter-examples/c7.yaml \
	emitter-examples/c8.yaml \
	emitter-examples/c9.yaml \
	emitter-examples/compact1.yaml \
	emitter-examples/compactblockmap.yaml \
	emitter-examples/complexkey.yaml \
	emitter-examples/complexkey2.yaml \
	emitter-examples/complexkey3.yaml \
	emitter-examples/complexkey4.yaml \
	emitter-examples/complexkey5.yaml \
	emitter-examples/complexkey6.yaml \
	emitter-examples/complexkey7.yaml \
	emitter-examples/complexkey8.yaml \
	emitter-examples/complexkey9.yaml \
	emitter-examples/docstartend.yaml \
	emitter-examples/dqscalar.yaml \
	emitter-examples/dqzero.yaml \
	emitter-examples/emoji.yaml \
	emitter-examples/emptydoc.yaml \
	emitter-examples/emptykey.yaml \
	emitter-examples/emptystream.yaml \
	emitter-examples/flow.yaml \
	emitter-examples/flow1.yaml \
	emitter-examples/flow2.yaml \
	emitter-examples/fold-tricky.yaml \
	emitter-examples/fold.yaml \
	emitter-examples/fold2.yaml \
	emitter-examples/fold3.yaml \
	emitter-examples/fold4.yaml \
	emitter-examples/fold5.yaml \
	emitter-examples/folded-endbreaks.yaml \
	emitter-examples/folded.yaml \
	emitter-examples/folded2.yaml \
	emitter-examples/folding.yaml \
	emitter-examples/global-tag.yaml \
	emitter-examples/invoice.yaml \
	emitter-examples/json.yaml \
	emitter-examples/keyflow.yaml \
	emitter-examples/keykey.yaml \
	emitter-examples/keykey2.yaml \
	emitter-examples/line.yaml \
	emitter-examples/literal-endbreaks.yaml \
	emitter-examples/literal.yaml \
	emitter-examples/literal1.yaml \
	emitter-examples/literal2.yaml \
	emitter-examples/literal3.yaml \
	emitter-examples/literal4.yaml \
	emitter-examples/mapping.yaml \
	emitter-examples/mergekeyspec.yaml \
	emitter-examples/multi-document.yaml \
	emitter-examples/multiline-quoted-key.yaml \
	emitter-examples/multiline-simple-key.yaml \
	emitter-examples/nodeprop.yaml \
	emitter-examples/nodeprop2.yaml \
	emitter-examples/numbers-flow.yaml \
	emitter-examples/numbers.yaml \
	emitter-examples/plain-scalars-with-commas.yaml \
	emitter-examples/plainlines.yaml \
	emitter-examples/plainscalar.yaml \
	emitter-examples/quoted.yaml \
	emitter-examples/quotedbackslash.yaml \
	emitter-examples/scalar-multiline.yaml \
	emitter-examples/scalar-singlequoted.yaml \
	emitter-examples/scalar-space.yaml \
	emitter-examples/scalar-space1.yaml \
	emitter-examples/scalars.yaml \
	emitter-examples/scalars2.yaml \
	emitter-examples/scanner-c-1.yaml \
	emitter-examples/scanner-c-10.yaml \
	emitter-examples/scanner-c-11.yaml \
	emitter-examples/scanner-c-12.yaml \
	emitter-examples/scanner-c-13.yaml \
	emitter-examples/scanner-c-2.yaml \
	emitter-examples/scanner-c-3.yaml \
	emitter-examples/scanner-c-4.yaml \
	emitter-examples/scanner-c-5.yaml \
	emitter-examples/scanner-c-6.yaml \
	emitter-examples/scanner-c-7.yaml \
	emitter-examples/scanner-c-8-2.yaml \
	emitter-examples/scanner-c-8.yaml \
	emitter-examples/scanner-c-9.yaml \
	emitter-examples/seq.yaml \
	emitter-examples/seq1.yaml \
	emitter-examples/seq2.yaml \
	emitter-examples/seq3.yaml \
	emitter-examples/seq4.yaml \
	emitter-examples/seq5.yaml \
	emitter-examples/seq6.yaml \
	emitter-examples/sets.yaml \
	emitter-examples/simple.yaml \
	emitter-examples/simple1.yaml \
	emitter-examples/simple2.yaml \
	emitter-examples/simpleanchor.yaml \
	emitter-examples/simpleanchor1.yaml \
	emitter-examples/simpleanchor2.yaml \
	emitter-examples/simpleanchor3.yaml \
	emitter-examples/simpleanchor4.yaml \
	emitter-examples/simplefolded.yaml \
	emitter-examples/simplekey.yaml \
	emitter-examples/simplekey1.yaml \
	emitter-examples/simplekey2.yaml \
	emitter-examples/simplekey3.yaml \
	emitter-examples/simplekey4.yaml \
	emitter-examples/simplekey5.yaml \
	emitter-examples/simpleliteral.yaml \
	emitter-examples/simpleseq.yaml \
	emitter-examples/simpleseq1.yaml \
	emitter-examples/singlepairimp.yaml \
	emitter-examples/singlepairimp2.yaml \
	emitter-examples/sqscalar.yaml \
	emitter-examples/sqscalarspace.yaml \
	emitter-examples/strings.yaml \
	emitter-examples/t.yaml \
	emitter-examples/t1.yaml \
	emitter-examples/t2.yaml \
	emitter-examples/t3.yaml \
	emitter-examples/t4.yaml \
	emitter-examples/t5.yaml \
	emitter-examples/tabsmix.yaml \
	emitter-examples/tagdirective.yaml \
	emitter-examples/tagesc.yaml \
	emitter-examples/tags-1.yaml \
	emitter-examples/tags.yaml \
	emitter-examples/test.yaml \
	emitter-examples/test1.yaml \
	emitter-examples/test2.yaml \
	emitter-examples/u.yaml \
	emitter-examples/u1.yaml \
	emitter-examples/u2.yaml \
	emitter-examples/u3.yaml \
	emitter-examples/utf8-simple.yaml \
	emitter-examples/utf8.yaml \
	emitter-examples/v.yaml \
	emitter-examples/v1.yaml \
	emitter-examples/v2.yaml \
	emitter-examples/version.yaml \
	emitter-examples/weirdplain.yaml \
	emitter-examples/ws0.yaml \
	emitter-examples/ws1.yaml \
	emitter-examples/ws2.yaml \
	emitter-examples/ws3.yaml \
	emitter-examples/y.yaml \
	emitter-examples/yaml-version.yaml \
	emitter-examples/yy.yaml \
	emitter-examples/zeroexplicit.yaml \
	test-errors/0002/=== \
	test-errors/0002/in.yaml \
	test-errors/0002/test.error \
	test-errors/0003/=== \
	test-errors/0003/in.yaml \
	test-errors/0003/test.error \
	test-errors/0004/=== \
	test-errors/0004/in.yaml \
	test-errors/0004/test.error \
	test-errors/0005/=== \
	test-errors/0005/in.yaml \
	test-errors/0005/test.error \
	test-errors/0006/=== \
	test-errors/0006/in.yaml \
	test-errors/0006/test.error \
	test-errors/0007/=== \
	test-errors/0007/in.yaml \
	test-errors/0007/test.error \
	test-errors/0008/=== \
	test-errors/0008/in.yaml \
	test-errors/0008/test.error \
	test-errors/0009/=== \
	test-errors/0009/in.yaml \
	test-errors/0009/test.error \
	test-errors/0010/=== \
	test-errors/0010/in.yaml \
	test-errors/0010/test.error \
	test-errors/0011/=== \
	test-errors/0011/in.yaml \
	test-errors/0011/test.error \
	test-errors/0012/=== \
	test-errors/0012/in.yaml \
	test-errors/0012/test.error \
	test-errors/0013/=== \
	test-errors/0013/in.yaml \
	test-errors/0013/test.error \
	test-errors/0014/=== \
	test-errors/0014/in.yaml \
	test-errors/0014/test.error

EXTRA_DIST += \
	reflection-data

EXTRA_DIST += \
	random4.sh \
	run-reflection.sh

# the cparse and round trip tests
EXTRA_DIST += \
	cparse/cases.txt \
	cparse/run-cparse-test.sh \
	cparse/cparse-tool.c \
	cparse/fuzz-input.c \
	cparse/fuzz-layout.py \
	cparse/fuzz-msvc.py \
	cparse/libclang-dump.c \
	cparse/comments-basic.c \
	cparse/comments-quirk.c \
	cparse/decls-basic.c \
	cparse/decls-bitfields.c \
	cparse/decls-char.c \
	cparse/decls-consts.c \
	cparse/decls-enums.c \
	cparse/decls-filc.c \
	cparse/decls-ilp32.c \
	cparse/decls-nullability.c \
	cparse/decls-records.c \
	cparse/decls-target.c \
	cparse/decls-typedef-align.c \
	cparse/decls-types.c \
	cparse/imacros.c \
	cparse/user-macros.h \
	cparse/inc1.h \
	cparse/inc2.h \
	cparse/pp-macros.c \
	cparse/predefs.c \
	cparse/sweep-headers.sh \
	wasm/run-wasm-tests.sh \
	cparse/expected \
	reflection-backend-dump.c \
	reflection-roundtrip \
	reflection-macros \
	run-reflection-roundtrip.sh
