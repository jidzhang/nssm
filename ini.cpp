#include "ini.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* Refuse absurdly large files.  A service configuration is a few kilobytes. */
#define INI_MAX_SIZE (4 * 1024 * 1024)

/* Long path aware buffer size, matching PATH_LENGTH in nssm.h. */
#define INI_PATH_LENGTH 32768

static void set_error(TCHAR* error, size_t errorlen, const TCHAR* format, ...)
{
	if (!error || !errorlen) return;

	va_list args;
	va_start(args, format);
	_vsntprintf_s(error, errorlen, _TRUNCATE, format, args);
	va_end(args);
}

static void win_error_string(unsigned long code, TCHAR* buffer, size_t buflen)
{
	if (!buffer || !buflen) return;
	buffer[0] = _T('\0');

	FormatMessage(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, code, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), buffer, (DWORD)buflen, NULL);

	/* FormatMessage() usually appends CRLF. */
	size_t len = _tcslen(buffer);
	while (len && (buffer[len - 1] == _T('\r') || buffer[len - 1] == _T('\n') || buffer[len - 1] == _T(' '))) buffer[--len] = _T('\0');
}

static int read_file(const TCHAR* path, unsigned char** data, size_t* size, TCHAR* error, size_t errorlen)
{
	*data = 0;
	*size = 0;

	HANDLE handle = CreateFile(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (handle == INVALID_HANDLE_VALUE)
	{
		TCHAR reason[512];
		win_error_string(GetLastError(), reason, _countof(reason));
		set_error(error, errorlen, _T("cannot open file: %s"), reason);
		return 1;
	}

	LARGE_INTEGER length;
	if (!GetFileSizeEx(handle, &length))
	{
		TCHAR reason[512];
		win_error_string(GetLastError(), reason, _countof(reason));
		CloseHandle(handle);
		set_error(error, errorlen, _T("cannot determine file size: %s"), reason);
		return 2;
	}
	if (length.QuadPart > INI_MAX_SIZE)
	{
		CloseHandle(handle);
		set_error(error, errorlen, _T("file is too large (limit %lu bytes)"), (unsigned long)INI_MAX_SIZE);
		return 3;
	}

	size_t total = (size_t)length.QuadPart;
	unsigned char* buffer = (unsigned char*)HeapAlloc(GetProcessHeap(), 0, total ? total : 1);
	if (!buffer)
	{
		CloseHandle(handle);
		set_error(error, errorlen, _T("out of memory"));
		return 4;
	}

	size_t done = 0;
	while (done < total)
	{
		DWORD chunk = (DWORD)((total - done) > 65536 ? 65536 : (total - done));
		DWORD got = 0;
		if (!ReadFile(handle, buffer + done, chunk, &got, NULL) || !got)
		{
			TCHAR reason[512];
			win_error_string(GetLastError(), reason, _countof(reason));
			HeapFree(GetProcessHeap(), 0, buffer);
			CloseHandle(handle);
			set_error(error, errorlen, _T("cannot read file: %s"), reason);
			return 5;
		}
		done += got;
	}

	CloseHandle(handle);
	*data = buffer;
	*size = total;
	return 0;
}

static int utf16_to_tchar(const wchar_t* utf16, size_t length, TCHAR** out)
{
#ifdef UNICODE
	TCHAR* buffer = (TCHAR*)HeapAlloc(GetProcessHeap(), 0, (length + 1) * sizeof(TCHAR));
	if (!buffer) return 1;
	if (length) memmove(buffer, utf16, length * sizeof(TCHAR));
	buffer[length] = _T('\0');
	*out = buffer;
	return 0;
#else
	int needed = WideCharToMultiByte(CP_ACP, 0, utf16, (int)length, NULL, 0, NULL, NULL);
	if (needed < 0) return 1;
	TCHAR* buffer = (TCHAR*)HeapAlloc(GetProcessHeap(), 0, (size_t)(needed + 1) * sizeof(TCHAR));
	if (!buffer) return 1;
	if (needed) WideCharToMultiByte(CP_ACP, 0, utf16, (int)length, buffer, needed, NULL, NULL);
	buffer[needed] = _T('\0');
	*out = buffer;
	return 0;
#endif
}

static int decode_utf16le(const unsigned char* data, size_t size, TCHAR** out)
{
	if (size % 2) return 1;
	if (size >= 2 && data[0] == 0xFF && data[1] == 0xFE)
	{
		data += 2;
		size -= 2;
	}

	size_t length = size / 2;
	wchar_t* buffer = (wchar_t*)HeapAlloc(GetProcessHeap(), 0, (length + 1) * sizeof(wchar_t));
	if (!buffer) return 2;

	for (size_t i = 0; i < length; i++)
	{
		wchar_t c = (wchar_t)(data[2 * i] | ((wchar_t)data[2 * i + 1] << 8));
		if (!c)
		{
			HeapFree(GetProcessHeap(), 0, buffer);
			return 3;
		}
		buffer[i] = c;
	}
	buffer[length] = 0;

	int ret = utf16_to_tchar(buffer, length, out);
	HeapFree(GetProcessHeap(), 0, buffer);
	return ret;
}

static int decode_utf16be(const unsigned char* data, size_t size, TCHAR** out)
{
	if (size % 2) return 1;
	if (size >= 2 && data[0] == 0xFE && data[1] == 0xFF)
	{
		data += 2;
		size -= 2;
	}

	size_t length = size / 2;
	wchar_t* buffer = (wchar_t*)HeapAlloc(GetProcessHeap(), 0, (length + 1) * sizeof(wchar_t));
	if (!buffer) return 2;

	for (size_t i = 0; i < length; i++)
	{
		wchar_t c = (wchar_t)(data[2 * i + 1] | ((wchar_t)data[2 * i] << 8));
		if (!c)
		{
			HeapFree(GetProcessHeap(), 0, buffer);
			return 3;
		}
		buffer[i] = c;
	}
	buffer[length] = 0;

	int ret = utf16_to_tchar(buffer, length, out);
	HeapFree(GetProcessHeap(), 0, buffer);
	return ret;
}

static int decode_multibyte(const unsigned char* data, size_t size, unsigned int codepage, bool strict, TCHAR** out)
{
	if (memchr(data, 0, size)) return 3;
	if (size > 0x7ffffff0) return 1;

	DWORD flags = strict ? MB_ERR_INVALID_CHARS : 0;
	int needed = MultiByteToWideChar(codepage, flags, (const char*)data, (int)size, NULL, 0);
	if (!needed) return 1;

	wchar_t* buffer = (wchar_t*)HeapAlloc(GetProcessHeap(), 0, ((size_t)needed + 1) * sizeof(wchar_t));
	if (!buffer) return 2;

	if (!MultiByteToWideChar(codepage, flags, (const char*)data, (int)size, buffer, needed))
	{
		HeapFree(GetProcessHeap(), 0, buffer);
		return 1;
	}
	buffer[needed] = 0;

	int ret = utf16_to_tchar(buffer, (size_t)needed, out);
	HeapFree(GetProcessHeap(), 0, buffer);
	return ret;
}

static int empty_text(TCHAR** out, TCHAR* error, size_t errorlen)
{
	*out = (TCHAR*)HeapAlloc(GetProcessHeap(), 0, sizeof(TCHAR));
	if (!*out)
	{
		set_error(error, errorlen, _T("out of memory"));
		return 1;
	}
	(*out)[0] = _T('\0');
	return 0;
}

int ini_decode(const unsigned char* data, size_t size, TCHAR** out, TCHAR* error, size_t errorlen)
{
	*out = 0;
	if (!size) return empty_text(out, error, errorlen);

	if (size >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF)
	{
		data += 3;
		size -= 3;
		if (!size) return empty_text(out, error, errorlen);
		if (!decode_multibyte(data, size, CP_UTF8, true, out)) return 0;
		set_error(error, errorlen, _T("invalid UTF-8 byte sequence"));
		return 1;
	}

	if (size >= 2 && data[0] == 0xFF && data[1] == 0xFE)
	{
		if (!decode_utf16le(data, size, out)) return 0;
		set_error(error, errorlen, _T("invalid UTF-16LE text (odd length or embedded NUL)"));
		return 1;
	}

	if (size >= 2 && data[0] == 0xFE && data[1] == 0xFF)
	{
		if (!decode_utf16be(data, size, out)) return 0;
		set_error(error, errorlen, _T("invalid UTF-16BE text (odd length or embedded NUL)"));
		return 1;
	}

	/* No BOM.  Prefer UTF-8 but fall back to the ANSI code page for files
	   written by older Windows editors. */
	if (!decode_multibyte(data, size, CP_UTF8, true, out)) return 0;
	if (!decode_multibyte(data, size, CP_ACP, false, out)) return 0;

	set_error(error, errorlen, _T("cannot decode file; save it as UTF-8 or UTF-16"));
	return 1;
}

static int ini_grow(ini_file_t* file)
{
	if (file->count < file->capacity) return 0;

	size_t capacity = file->capacity ? file->capacity * 2 : 16;
	size_t bytes = capacity * sizeof(ini_entry_t);
	ini_entry_t* entries;
	if (file->entries) entries = (ini_entry_t*)HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, file->entries, bytes);
	else entries = (ini_entry_t*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, bytes);
	if (!entries) return 1;

	file->entries = entries;
	file->capacity = capacity;
	return 0;
}

static int ini_add(ini_file_t* file, const TCHAR* key, size_t keylen, const TCHAR* value, size_t vallen, unsigned long line)
{
	if (ini_grow(file)) return 1;

	TCHAR* k = (TCHAR*)HeapAlloc(GetProcessHeap(), 0, (keylen + 1) * sizeof(TCHAR));
	TCHAR* v = (TCHAR*)HeapAlloc(GetProcessHeap(), 0, (vallen + 1) * sizeof(TCHAR));
	if (!k || !v)
	{
		if (k) HeapFree(GetProcessHeap(), 0, k);
		if (v) HeapFree(GetProcessHeap(), 0, v);
		return 2;
	}

	if (keylen) memmove(k, key, keylen * sizeof(TCHAR));
	k[keylen] = _T('\0');
	if (vallen) memmove(v, value, vallen * sizeof(TCHAR));
	v[vallen] = _T('\0');

	ini_entry_t* entry = &file->entries[file->count++];
	entry->key = k;
	entry->value = v;
	entry->line = line;
	return 0;
}

static bool key_has_space(const TCHAR* key, size_t len)
{
	for (size_t i = 0; i < len; i++) if (_istspace((_TUCHAR)key[i])) return true;
	return false;
}

void ini_file_init(ini_file_t* file)
{
	if (!file) return;
	file->path = 0;
	file->dir = 0;
	file->entries = 0;
	file->count = 0;
	file->capacity = 0;
}

void ini_file_free(ini_file_t* file)
{
	if (!file) return;

	if (file->entries)
	{
		for (size_t i = 0; i < file->count; i++)
		{
			if (file->entries[i].key) HeapFree(GetProcessHeap(), 0, file->entries[i].key);
			if (file->entries[i].value) HeapFree(GetProcessHeap(), 0, file->entries[i].value);
		}
		HeapFree(GetProcessHeap(), 0, file->entries);
	}
	if (file->path) HeapFree(GetProcessHeap(), 0, file->path);
	if (file->dir) HeapFree(GetProcessHeap(), 0, file->dir);

	ini_file_init(file);
}

static int split_directory(TCHAR* path, TCHAR** dir)
{
	TCHAR* last = 0;
	for (TCHAR* s = path; *s; s++)
	{
		if (*s == _T('\\') || *s == _T('/')) last = s;
	}
	if (!last) return 1;

	size_t len = (size_t)(last - path) + 1;
	TCHAR* buffer = (TCHAR*)HeapAlloc(GetProcessHeap(), 0, (len + 1) * sizeof(TCHAR));
	if (!buffer) return 2;

	memmove(buffer, path, len * sizeof(TCHAR));
	buffer[len] = _T('\0');
	*dir = buffer;
	return 0;
}

int ini_load(const TCHAR* path, ini_file_t* file, TCHAR* error, size_t errorlen)
{
	ini_file_init(file);
	if (!path || !path[0])
	{
		set_error(error, errorlen, _T("no file name supplied"));
		return 1;
	}

	TCHAR* full = (TCHAR*)HeapAlloc(GetProcessHeap(), 0, INI_PATH_LENGTH * sizeof(TCHAR));
	if (!full)
	{
		set_error(error, errorlen, _T("out of memory"));
		return 2;
	}

	if (!GetFullPathName(path, INI_PATH_LENGTH, full, NULL))
	{
		TCHAR reason[512];
		win_error_string(GetLastError(), reason, _countof(reason));
		HeapFree(GetProcessHeap(), 0, full);
		set_error(error, errorlen, _T("cannot resolve path: %s"), reason);
		return 3;
	}

	size_t pathlen = _tcslen(full);
	file->path = (TCHAR*)HeapAlloc(GetProcessHeap(), 0, (pathlen + 1) * sizeof(TCHAR));
	if (!file->path)
	{
		HeapFree(GetProcessHeap(), 0, full);
		set_error(error, errorlen, _T("out of memory"));
		return 4;
	}
	memmove(file->path, full, (pathlen + 1) * sizeof(TCHAR));
	HeapFree(GetProcessHeap(), 0, full);

	if (split_directory(file->path, &file->dir))
	{
		set_error(error, errorlen, _T("cannot determine the directory containing the file"));
		ini_file_free(file);
		return 4;
	}

	unsigned char* data = 0;
	size_t size = 0;
	int ret = read_file(file->path, &data, &size, error, errorlen);
	if (ret)
	{
		ini_file_free(file);
		return 5;
	}

	TCHAR* text = 0;
	if (ini_decode(data, size, &text, error, errorlen))
	{
		HeapFree(GetProcessHeap(), 0, data);
		ini_file_free(file);
		return 6;
	}
	HeapFree(GetProcessHeap(), 0, data);

	const TCHAR* s = text;
	unsigned long line = 1;
	while (*s)
	{
		const TCHAR* begin = s;
		while (*s && *s != _T('\r') && *s != _T('\n')) s++;
		const TCHAR* end = s;

		if (*s == _T('\r'))
		{
			s++;
			if (*s == _T('\n')) s++;
		}
		else if (*s == _T('\n')) s++;

		while (begin < end && _istspace((_TUCHAR)*begin)) begin++;
		while (end > begin && _istspace((_TUCHAR)end[-1])) end--;

		if (begin == end || *begin == _T(';') || *begin == _T('#'))
		{
			line++;
			continue;
		}

		if (*begin == _T('['))
		{
			set_error(error, errorlen, _T("line %lu: sections are not supported"), line);
			HeapFree(GetProcessHeap(), 0, text);
			ini_file_free(file);
			return 7;
		}

		const TCHAR* equals = begin;
		while (equals < end && *equals != _T('=')) equals++;
		if (equals == end)
		{
			set_error(error, errorlen, _T("line %lu: expected Key=Value"), line);
			HeapFree(GetProcessHeap(), 0, text);
			ini_file_free(file);
			return 8;
		}

		const TCHAR* key = begin;
		const TCHAR* keyend = equals;
		while (keyend > key && _istspace((_TUCHAR)keyend[-1])) keyend--;

		const TCHAR* value = equals + 1;
		const TCHAR* valueend = end;
		while (value < valueend && _istspace((_TUCHAR)*value)) value++;
		while (valueend > value && _istspace((_TUCHAR)valueend[-1])) valueend--;

		if (key == keyend)
		{
			set_error(error, errorlen, _T("line %lu: empty key"), line);
			HeapFree(GetProcessHeap(), 0, text);
			ini_file_free(file);
			return 9;
		}
		if (key_has_space(key, (size_t)(keyend - key)))
		{
			set_error(error, errorlen, _T("line %lu: key must not contain whitespace"), line);
			HeapFree(GetProcessHeap(), 0, text);
			ini_file_free(file);
			return 10;
		}

		if (valueend - value >= 2 && value[0] == _T('"') && valueend[-1] == _T('"'))
		{
			value++;
			valueend--;
		}

		if (ini_add(file, key, (size_t)(keyend - key), value, (size_t)(valueend - value), line))
		{
			set_error(error, errorlen, _T("out of memory"));
			HeapFree(GetProcessHeap(), 0, text);
			ini_file_free(file);
			return 11;
		}

		line++;
	}

	HeapFree(GetProcessHeap(), 0, text);
	return 0;
}
