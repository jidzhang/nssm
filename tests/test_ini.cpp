#include "../catch.hpp"
#include "../ini.h"

#include <windows.h>
#include <tchar.h>
#include <stdio.h>
#include <string.h>
#include <string>

typedef std::basic_string<TCHAR> tstring;

static tstring ini_temp_path(const TCHAR* tag)
{
	TCHAR dir[MAX_PATH];
	DWORD len = GetTempPath(_countof(dir), dir);
	REQUIRE(len > 0);

	static unsigned long counter = 0;
	TCHAR path[MAX_PATH];
	_sntprintf_s(path, _countof(path), _TRUNCATE, _T("%snssm_ini_%lu_%lu_%s.ini"), dir, (unsigned long)GetCurrentProcessId(), ++counter, tag);
	return tstring(path);
}

static void ini_write_bytes(const TCHAR* path, const void* data, DWORD size)
{
	HANDLE handle = CreateFile(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	REQUIRE(handle != INVALID_HANDLE_VALUE);
	DWORD written = 0;
	REQUIRE(WriteFile(handle, data, size, &written, NULL) != 0);
	REQUIRE(written == size);
	CloseHandle(handle);
}

static void ini_write_text(const TCHAR* path, const char* text)
{
	ini_write_bytes(path, text, (DWORD)strlen(text));
}

TEST_CASE("INI parses flat UTF-8 with comments and duplicates", "[ini]")
{
	tstring path = ini_temp_path(_T("basic"));
	ini_write_text(path.c_str(),
		"; leading comment\r\n"
		"# another comment\r\n"
		"\r\n"
		"Application=C:\\app\\svc.exe\r\n"
		"AppParameters=--port 8080\r\n"
		"AppDirectory=\"C:\\Program Files\\app\"\r\n"
		"AppEnvironmentExtra=FOO=bar\r\n"
		"AppEnvironmentExtra=BAZ=qux\r\n");

	ini_file_t file;
	TCHAR error[512];
	REQUIRE(ini_load(path.c_str(), &file, error, _countof(error)) == 0);
	REQUIRE(file.count == 5);

	REQUIRE(tstring(file.entries[0].key) == _T("Application"));
	REQUIRE(tstring(file.entries[0].value) == _T("C:\\app\\svc.exe"));
	REQUIRE(file.entries[0].line == 4);

	REQUIRE(tstring(file.entries[1].key) == _T("AppParameters"));
	REQUIRE(tstring(file.entries[1].value) == _T("--port 8080"));

	REQUIRE(tstring(file.entries[2].value) == _T("C:\\Program Files\\app"));

	REQUIRE(tstring(file.entries[3].key) == _T("AppEnvironmentExtra"));
	REQUIRE(tstring(file.entries[3].value) == _T("FOO=bar"));
	REQUIRE(tstring(file.entries[4].value) == _T("BAZ=qux"));

	REQUIRE(tstring(file.path) == path);
	REQUIRE(tstring(file.dir).size() > 0);
	REQUIRE(file.dir[_tcslen(file.dir) - 1] == _T('\\'));

	ini_file_free(&file);
	DeleteFile(path.c_str());
}

TEST_CASE("INI parses UTF-16LE and UTF-16BE", "[ini]")
{
	const TCHAR* content = _T("Application=C:\\x.exe\r\nName=Hello\r\n");

	/* UTF-16LE with BOM. */
	{
		tstring path = ini_temp_path(_T("utf16le"));
		size_t chars = _tcslen(content);
		unsigned char* bytes = (unsigned char*)HeapAlloc(GetProcessHeap(), 0, 2 + chars * 2);
		REQUIRE(bytes != 0);
		bytes[0] = 0xFF;
		bytes[1] = 0xFE;
		for (size_t i = 0; i < chars; i++)
		{
			bytes[2 + i * 2] = (unsigned char)(content[i] & 0xff);
			bytes[3 + i * 2] = (unsigned char)((content[i] >> 8) & 0xff);
		}
		ini_write_bytes(path.c_str(), bytes, (DWORD)(2 + chars * 2));
		HeapFree(GetProcessHeap(), 0, bytes);

		ini_file_t file;
		TCHAR error[512];
		REQUIRE(ini_load(path.c_str(), &file, error, _countof(error)) == 0);
		REQUIRE(file.count == 2);
		REQUIRE(tstring(file.entries[0].value) == _T("C:\\x.exe"));
		REQUIRE(tstring(file.entries[1].key) == _T("Name"));
		REQUIRE(tstring(file.entries[1].value) == _T("Hello"));
		ini_file_free(&file);
		DeleteFile(path.c_str());
	}

	/* UTF-16BE with BOM. */
	{
		tstring path = ini_temp_path(_T("utf16be"));
		size_t chars = _tcslen(content);
		unsigned char* bytes = (unsigned char*)HeapAlloc(GetProcessHeap(), 0, 2 + chars * 2);
		REQUIRE(bytes != 0);
		bytes[0] = 0xFE;
		bytes[1] = 0xFF;
		for (size_t i = 0; i < chars; i++)
		{
			bytes[2 + i * 2] = (unsigned char)((content[i] >> 8) & 0xff);
			bytes[3 + i * 2] = (unsigned char)(content[i] & 0xff);
		}
		ini_write_bytes(path.c_str(), bytes, (DWORD)(2 + chars * 2));
		HeapFree(GetProcessHeap(), 0, bytes);

		ini_file_t file;
		TCHAR error[512];
		REQUIRE(ini_load(path.c_str(), &file, error, _countof(error)) == 0);
		REQUIRE(file.count == 2);
		REQUIRE(tstring(file.entries[1].value) == _T("Hello"));
		ini_file_free(&file);
		DeleteFile(path.c_str());
	}
}

TEST_CASE("INI rejects malformed input", "[ini]")
{
	/* Missing equals. */
	{
		tstring path = ini_temp_path(_T("bad1"));
		ini_write_text(path.c_str(), "Application\r\n");
		ini_file_t file;
		TCHAR error[512];
		REQUIRE(ini_load(path.c_str(), &file, error, _countof(error)) != 0);
		REQUIRE(tstring(error).find(_T("line 1")) != tstring::npos);
		ini_file_free(&file);
		DeleteFile(path.c_str());
	}

	/* Section header. */
	{
		tstring path = ini_temp_path(_T("bad2"));
		ini_write_text(path.c_str(), "[service]\r\nApplication=C:\\x.exe\r\n");
		ini_file_t file;
		TCHAR error[512];
		REQUIRE(ini_load(path.c_str(), &file, error, _countof(error)) != 0);
		REQUIRE(tstring(error).find(_T("sections")) != tstring::npos);
		ini_file_free(&file);
		DeleteFile(path.c_str());
	}

	/* Empty key. */
	{
		tstring path = ini_temp_path(_T("bad3"));
		ini_write_text(path.c_str(), "=value\r\n");
		ini_file_t file;
		TCHAR error[512];
		REQUIRE(ini_load(path.c_str(), &file, error, _countof(error)) != 0);
		ini_file_free(&file);
		DeleteFile(path.c_str());
	}

	/* Missing file. */
	{
		ini_file_t file;
		TCHAR error[512];
		REQUIRE(ini_load(_T("Z:\\definitely\\missing\\nssm.ini"), &file, error, _countof(error)) != 0);
		REQUIRE(tstring(error).size() > 0);
		ini_file_free(&file);
	}
}

TEST_CASE("INI accepts a UTF-8 BOM-only file as empty", "[ini]")
{
	tstring path = ini_temp_path(_T("bomonly"));
	const unsigned char bom[3] = { 0xEF, 0xBB, 0xBF };
	ini_write_bytes(path.c_str(), bom, sizeof(bom));

	ini_file_t file;
	TCHAR error[512];
	REQUIRE(ini_load(path.c_str(), &file, error, _countof(error)) == 0);
	REQUIRE(file.count == 0);

	ini_file_free(&file);
	DeleteFile(path.c_str());
}

TEST_CASE("INI keeps empty values and trims whitespace", "[ini]")
{
	tstring path = ini_temp_path(_T("trim"));
	ini_write_text(path.c_str(),
		"  Application  =  C:\\app.exe  \r\n"
		"AppDirectory=\r\n"
		"AppParameters=\t--flag\t\r\n");

	ini_file_t file;
	TCHAR error[512];
	REQUIRE(ini_load(path.c_str(), &file, error, _countof(error)) == 0);
	REQUIRE(file.count == 3);
	REQUIRE(tstring(file.entries[0].key) == _T("Application"));
	REQUIRE(tstring(file.entries[0].value) == _T("C:\\app.exe"));
	REQUIRE(tstring(file.entries[1].value) == _T(""));
	REQUIRE(tstring(file.entries[2].value) == _T("--flag"));

	ini_file_free(&file);
	DeleteFile(path.c_str());
}
