#include "../catch.hpp"
#include <windows.h>
#include <tchar.h>
#include <stdlib.h>

/* Declaration from nssm_util.h */
bool is_reparse_point(const TCHAR* path);

/*
  Security regression: io.cpp opens/copies/moves/truncates log files with APIs
  that follow reparse points (symlinks/junctions). When NSSM runs as SYSTEM and
  the log directory is writable by a less-privileged user who can create such
  links, that becomes an arbitrary file read/write/truncate primitive.
  is_reparse_point() is the guard NSSM consults before touching a log path.
*/

TEST_CASE("is_reparse_point: normal file is not a reparse point", "[reparse]")
{
  TCHAR dir[MAX_PATH];
  REQUIRE(GetTempPath(_countof(dir), dir) != 0);

  TCHAR path[MAX_PATH];
  REQUIRE(GetTempFileName(dir, _T("nsm"), 0, path) != 0);

  REQUIRE(is_reparse_point(path) == false);

  DeleteFile(path);
}

TEST_CASE("is_reparse_point: nonexistent path is not a reparse point", "[reparse]")
{
  REQUIRE(is_reparse_point(_T("Z:\\no_such_nssm_test_dir_12345\\missing")) == false);
}

TEST_CASE("is_reparse_point: junction is detected", "[reparse]")
{
  TCHAR base[MAX_PATH];
  REQUIRE(GetTempPath(_countof(base), base) != 0);

  /* Reserve two unique names (GetTempFileName also creates a file). */
  TCHAR target[MAX_PATH];
  TCHAR link[MAX_PATH];
  REQUIRE(GetTempFileName(base, _T("nsm"), 0, target) != 0);
  REQUIRE(GetTempFileName(base, _T("nsm"), 0, link) != 0);

  /* Convert target name into an empty directory; free link name for mklink. */
  DeleteFile(target);
  REQUIRE(CreateDirectory(target, NULL) != 0);
  DeleteFile(link);

  /* mklink /J creates a junction without requiring any privilege. */
  TCHAR cmd[2 * MAX_PATH + 64];
  _sntprintf_s(cmd, _countof(cmd), _TRUNCATE, _T("cmd /c mklink /J \"%s\" \"%s\""), link, target);
  REQUIRE(_tsystem(cmd) == 0);

  REQUIRE(is_reparse_point(link) == true);

  RemoveDirectory(link);
  RemoveDirectory(target);
}
