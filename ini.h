#ifndef INI_H
#define INI_H

/*
  Minimal INI reader used by the declarative configuration front-end.

  This module deliberately has no NSSM dependencies so it can be unit tested
  on its own.  It understands:

    - UTF-8 (with or without BOM), UTF-16LE and UTF-16BE files
    - full-line comments introduced by ';' or '#'
    - Key=Value and Key.Sub=Value
    - repeated keys (the caller decides whether that is legal)
    - optional double quotes around a value

  Sections are not supported; a line beginning with '[' is an error so that
  a mistakenly pasted XML/WinSW file fails loudly instead of being ignored.
*/

/* Match nssm.h so the parser can be compiled standalone with VS2008. */
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0500
#endif

#include <windows.h>
#include <tchar.h>
#include <stddef.h>

typedef struct
{
	TCHAR* key;
	TCHAR* value;
	unsigned long line;
} ini_entry_t;

typedef struct
{
	TCHAR* path;
	TCHAR* dir;
	ini_entry_t* entries;
	size_t count;
	size_t capacity;
} ini_file_t;

void ini_file_init(ini_file_t* file);
void ini_file_free(ini_file_t* file);

/*
  Loads path into file.  Returns 0 on success.  On failure returns non-zero
  and, if error is not NULL, stores a human readable reason in it.
*/
int ini_load(const TCHAR* path, ini_file_t* file, TCHAR* error, size_t errorlen);

/*
  Decodes a text buffer (UTF-8 with or without BOM, UTF-16LE/BE with BOM, or
  the ANSI code page) into a newly allocated NUL-terminated TCHAR string.
  Returns 0 on success.  The caller must HeapFree() the result.
*/
int ini_decode(const unsigned char* data, size_t size, TCHAR** text, TCHAR* error, size_t errorlen);

#endif
