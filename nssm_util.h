#ifndef NSSM_UTIL_H
#define NSSM_UTIL_H

/*
  Pure utility functions extracted from nssm.cpp and service.cpp
  for testability and deduplication with tests/nssm_testable.cpp.
*/

#include <windows.h>
#include <tchar.h>

/* String utilities (from nssm.cpp) */
int str_equiv(const TCHAR* a, const TCHAR* b);
int str_number(const TCHAR* string, unsigned long* number, TCHAR** bogus);
int str_number(const TCHAR* string, unsigned long* number);
int quote(const TCHAR* unquoted, TCHAR* buffer, size_t buflen);
void strip_basename(TCHAR* buffer);

/*
  Expand %VAR% references in src into dst, whose capacity is dst_cch TCHARs
  (NOT bytes). Returns 0 if the fully-expanded string (including the NUL
  terminator) fits in dst; non-zero if it does not fit or the call fails.
  dst_cch is deliberately in TCHAR units to avoid the historic byte/TCHAR
  confusion that caused buffer overflows in get_string().
*/
int expand_string(const TCHAR* src, TCHAR* dst, unsigned long dst_cch);

/*
  Returns true if path is a reparse point (symbolic link or junction) that
  file APIs would silently follow. NSSM refuses to read/write log files
  through such links to avoid SYSTEM-privileged arbitrary file operations.
*/
bool is_reparse_point(const TCHAR* path);

/* Priority utilities (from service.cpp) */
unsigned long priority_mask();
int priority_constant_to_index(unsigned long constant);
unsigned long priority_index_to_constant(int index);

/* Affinity utilities (from service.cpp) */
int affinity_mask_to_string(__int64 mask, TCHAR** string);
int affinity_string_to_mask(TCHAR* string, __int64* mask);

#endif
