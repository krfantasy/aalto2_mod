#define AALTO2MOD_TEST_NO_MAIN
#include "test_main.cpp"

#include "log.hpp"

#include <cstdio>
#include <cstdlib>

TEST(logLine_appends_lines_to_the_configured_file)
{
    const char* path = "/tmp/aalto2mod_test.log";
    setenv("AALTO2MOD_LOG", path, 1);
    remove(path);
    aalto2mod::logLine("hello");
    aalto2mod::logLine("world");
    CHECK_EQ(readFile(path), std::string("hello\nworld\n"));
}
