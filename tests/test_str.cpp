#include "../catch.hpp"
#include <windows.h>
#include <tchar.h>
#include <stdlib.h>

/* Declarations from nssm_testable.cpp */
int str_equiv(const TCHAR* a, const TCHAR* b);
int str_number(const TCHAR* string, unsigned long* number);
int expand_string(const TCHAR* src, TCHAR* dst, unsigned long dst_cch);

TEST_CASE("str_equiv: identical strings return 1", "[str_equiv]")
{
  REQUIRE(str_equiv(_T("hello"), _T("hello")) == 1);
  REQUIRE(str_equiv(_T(""), _T("")) == 1);
  REQUIRE(str_equiv(_T("NSSM"), _T("NSSM")) == 1);
}

TEST_CASE("str_equiv: different case returns 1", "[str_equiv]")
{
  REQUIRE(str_equiv(_T("hello"), _T("HELLO")) == 1);
  REQUIRE(str_equiv(_T("NsSm"), _T("nSSm")) == 1);
  REQUIRE(str_equiv(_T("Install"), _T("INSTALL")) == 1);
}

TEST_CASE("str_equiv: different strings return 0", "[str_equiv]")
{
  REQUIRE(str_equiv(_T("hello"), _T("world")) == 0);
  REQUIRE(str_equiv(_T("abc"), _T("abd")) == 0);
}

TEST_CASE("str_equiv: different lengths return 0", "[str_equiv]")
{
  REQUIRE(str_equiv(_T("hello"), _T("helloworld")) == 0);
  REQUIRE(str_equiv(_T("long"), _T("lo")) == 0);
  REQUIRE(str_equiv(_T("a"), _T("ab")) == 0);
}

TEST_CASE("str_equiv: empty strings return 1", "[str_equiv]")
{
  REQUIRE(str_equiv(_T(""), _T("")) == 1);
}

TEST_CASE("str_number: valid number string", "[str_number]")
{
  unsigned long num = 0;
  REQUIRE(str_number(_T("123"), &num) == 0);
  REQUIRE(num == 123);

  REQUIRE(str_number(_T("0"), &num) == 0);
  REQUIRE(num == 0);

  REQUIRE(str_number(_T("4294967295"), &num) == 0);
  REQUIRE(num == 4294967295UL);
}

TEST_CASE("str_number: NULL string returns 1", "[str_number]")
{
  unsigned long num = 0;
  REQUIRE(str_number(NULL, &num) == 1);
}

TEST_CASE("str_number: non-numeric string returns 2", "[str_number]")
{
  unsigned long num = 0;
  REQUIRE(str_number(_T("abc"), &num) == 2);
  REQUIRE(str_number(_T("12abc"), &num) == 2);
}

TEST_CASE("str_number: hex and octal strings", "[str_number]")
{
  unsigned long num = 0;
  REQUIRE(str_number(_T("0xFF"), &num) == 0);
  REQUIRE(num == 255);

  REQUIRE(str_number(_T("010"), &num) == 0);
  REQUIRE(num == 8);
}

/*
  Security regression: get_string() used to pass a BYTE count to
  ExpandEnvironmentStrings() where a TCHAR count was expected, so on UNICODE
  builds the capacity was overstated 2x and a long REG_EXPAND_SZ value could
  overflow its destination. expand_string() takes dst_cch in TCHAR units.
*/
TEST_CASE("expand_string: literal string fits", "[expand]")
{
  TCHAR dst[64];
  REQUIRE(expand_string(_T("hello world"), dst, _countof(dst)) == 0);
  REQUIRE(_tcscmp(dst, _T("hello world")) == 0);
}

TEST_CASE("expand_string: expands %VAR%", "[expand]")
{
  SetEnvironmentVariable(_T("NSSM_TEST_VAR"), _T("value123"));
  TCHAR dst[64];
  REQUIRE(expand_string(_T("[%NSSM_TEST_VAR%]"), dst, _countof(dst)) == 0);
  REQUIRE(_tcscmp(dst, _T("[value123]")) == 0);
  SetEnvironmentVariable(_T("NSSM_TEST_VAR"), NULL);
}

TEST_CASE("expand_string: too-long expansion rejected without overrun", "[expand]")
{
  /*
    A 150-char value exceeds the 99-TCHAR capacity we report, but would still
    "fit" if dst_cch were misinterpreted as a byte count (198 on UNICODE).
    That window is exactly where the original byte/TCHAR bug overflowed, so it
    is the case that must be caught here.
  */
  TCHAR big[200];
  size_t i;
  for (i = 0; i < 150; i++) big[i] = _T('x');
  big[150] = _T('\0');
  SetEnvironmentVariable(_T("NSSM_TEST_BIG"), big);

  TCHAR dst[256]; /* oversized so any overflow stays in-bounds (no stack smash) */
  for (i = 0; i < _countof(dst); i++) dst[i] = (TCHAR)0xABCD;

  int ret = expand_string(_T("%NSSM_TEST_BIG%"), dst, 99);
  REQUIRE(ret != 0);
  /* Nothing at or beyond the reported 99-TCHAR capacity may have been written. */
  REQUIRE(dst[99] == (TCHAR)0xABCD);

  SetEnvironmentVariable(_T("NSSM_TEST_BIG"), NULL);
}
