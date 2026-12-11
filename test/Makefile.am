EXTRA_DIST             = lib.sh $(TESTS)
AM_TESTS_ENVIRONMENT   = MCJOIN=$(top_builddir)/src/mcjoin;
AM_TESTS_ENVIRONMENT  += export MCJOIN;
TEST_EXTENSIONS        = .sh
SH_LOG_COMPILER        = sh

TESTS                  = basic.sh
TESTS                 += ssm.sh
TESTS                 += exclude.sh
TESTS                 += version.sh
TESTS                 += timeout.sh
TESTS                 += loss.sh
