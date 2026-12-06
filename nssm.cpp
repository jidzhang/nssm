#include "nssm.h"
#include "config_file.h"

extern unsigned long tls_index;
extern BOOL is_admin;
extern imports_t imports;

static TCHAR unquoted_imagepath[PATH_LENGTH];
static TCHAR imagepath[PATH_LENGTH];
static TCHAR imageargv0[PATH_LENGTH];

void nssm_exit(int status)
{
	free_imports();
	unsetup_utf8();
	exit(status);
}

/* User requested us to print our version. */
static bool is_version(const TCHAR* s)
{
	if (!s || !*s) return false;
	/* /version, /v, -v, -V, -version, --version */
	if (*s == _T('/') || *s == _T('-')) s++;
	if (*s == _T('-')) s++;
	return str_equiv(s, _T("v")) || str_equiv(s, _T("version"));
}


/* How to use me correctly */
int usage(int ret)
{
	if ((!GetConsoleWindow() || !GetStdHandle(STD_OUTPUT_HANDLE)) && GetProcessWindowStation()) popup_message(0, MB_OK, NSSM_MESSAGE_USAGE, NSSM_VERSION, NSSM_CONFIGURATION, NSSM_DATE);
	else print_message(stderr, NSSM_MESSAGE_USAGE, NSSM_VERSION, NSSM_CONFIGURATION, NSSM_DATE);
	return(ret);
}

void check_admin()
{
	is_admin = false;

	/* Lifted from MSDN examples */
	PSID AdministratorsGroup;
	SID_IDENTIFIER_AUTHORITY NtAuthority = SECURITY_NT_AUTHORITY;
	if (!AllocateAndInitializeSid(&NtAuthority, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &AdministratorsGroup)) return;
	CheckTokenMembership(0, AdministratorsGroup, /*XXX*/(PBOOL)&is_admin);
	FreeSid(AdministratorsGroup);
}

static int elevate(int argc, TCHAR** argv, unsigned long message)
{
	print_message(stderr, message);

	SHELLEXECUTEINFO sei;
	ZeroMemory(&sei, sizeof(sei));
	sei.cbSize = sizeof(sei);
	sei.lpVerb = _T("runas");
	sei.lpFile = (TCHAR*)nssm_imagepath();

	TCHAR* args = (TCHAR*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, EXE_LENGTH * sizeof(TCHAR));
	if (!args)
	{
		print_message(stderr, NSSM_MESSAGE_OUT_OF_MEMORY, _T("GetCommandLine()"), _T("elevate()"));
		return 111;
	}

	/* Get command line, which includes the path to NSSM, and skip that part. */
	_sntprintf_s(args, EXE_LENGTH, _TRUNCATE, _T("%s"), GetCommandLine());
	size_t s = _tcslen(argv[0]) + 1;
	if (args[0] == _T('"')) s += 2;
	while (isspace(args[s])) s++;

	sei.lpParameters = args + s;
	sei.nShow = SW_SHOW;

	unsigned long exitcode = 0;
	if (!ShellExecuteEx(&sei)) exitcode = 100;

	HeapFree(GetProcessHeap(), 0, (void*)args);
	return exitcode;
}

int num_cpus()
{
	DWORD_PTR i, affinity, system_affinity;
	if (!GetProcessAffinityMask(GetCurrentProcess(), &affinity, &system_affinity)) return 64;
	for (i = 0; system_affinity & ((__int64)(1Ui64 << i)); i++) if (i == 64) break;
	return (int)i;
}

const TCHAR* nssm_unquoted_imagepath()
{
	return unquoted_imagepath;
}

const TCHAR* nssm_imagepath()
{
	return imagepath;
}

const TCHAR* nssm_exe()
{
	return imageargv0;
}

/*
  Subcommand handlers.  Each consumes (argc, argv) - the original, untrimmed
  arguments - and exits the process via nssm_exit(); none of them return.
*/
static void cmd_start(int argc, TCHAR** argv)
{
	nssm_exit(control_service(NSSM_SERVICE_CONTROL_START, argc - 2, argv + 2));
}

static void cmd_stop(int argc, TCHAR** argv)
{
	nssm_exit(control_service(SERVICE_CONTROL_STOP, argc - 2, argv + 2));
}

static void cmd_restart(int argc, TCHAR** argv)
{
	int ret = control_service(SERVICE_CONTROL_STOP, argc - 2, argv + 2);
	if (ret) nssm_exit(ret);
	nssm_exit(control_service(NSSM_SERVICE_CONTROL_START, argc - 2, argv + 2));
}

static void cmd_pause(int argc, TCHAR** argv)
{
	nssm_exit(control_service(SERVICE_CONTROL_PAUSE, argc - 2, argv + 2));
}

static void cmd_continue(int argc, TCHAR** argv)
{
	nssm_exit(control_service(SERVICE_CONTROL_CONTINUE, argc - 2, argv + 2));
}

static void cmd_status(int argc, TCHAR** argv)
{
	nssm_exit(control_service(SERVICE_CONTROL_INTERROGATE, argc - 2, argv + 2));
}

static void cmd_statuscode(int argc, TCHAR** argv)
{
	nssm_exit(control_service(SERVICE_CONTROL_INTERROGATE, argc - 2, argv + 2, true));
}

static void cmd_rotate(int argc, TCHAR** argv)
{
	nssm_exit(control_service(NSSM_SERVICE_CONTROL_ROTATE, argc - 2, argv + 2));
}

/*
  Parse "nssm apply <service> --config <file> [--password-file <file>]".
  Also used by diff, which accepts the same arguments.
*/
static bool parse_config_command(int argc, TCHAR** argv, const TCHAR** service, const TCHAR** path, const TCHAR** password_file)
{
	*service = 0;
	*path = 0;
	*password_file = 0;

	if (argc < 5) return false;
	*service = argv[2];

	for (int i = 3; i < argc; i++)
	{
		if (!_tcscmp(argv[i], _T("--config")))
		{
			if (*path || i + 1 >= argc) return false;
			*path = argv[++i];
		}
		else if (!_tcscmp(argv[i], _T("--password-file")))
		{
			if (*password_file || i + 1 >= argc) return false;
			*password_file = argv[++i];
		}
		else return false;
	}

	return *path != 0;
}

/*
  Parse "nssm install --config <file> [--password-file <file>]" and
  "nssm install <service> --config <file> [--password-file <file>]".
  Returns false for the legacy positional install syntax.
*/
static bool parse_install_config(int argc, TCHAR** argv, const TCHAR** service, const TCHAR** path, const TCHAR** password_file)
{
	*service = 0;
	*path = 0;
	*password_file = 0;

	int i = 2;
	if (i < argc && !_tcscmp(argv[i], _T("--config"))) i++;
	else if (i + 1 < argc && !_tcscmp(argv[i + 1], _T("--config")))
	{
		*service = argv[i];
		i += 2;
	}
	else return false;

	if (i >= argc) return false;
	*path = argv[i++];

	while (i < argc)
	{
		if (!_tcscmp(argv[i], _T("--password-file")))
		{
			if (*password_file || i + 1 >= argc) return false;
			*password_file = argv[++i];
			i++;
		}
		else return false;
	}

	return true;
}

static void cmd_install(int argc, TCHAR** argv)
{
	const TCHAR* service = 0;
	const TCHAR* path = 0;
	const TCHAR* password_file = 0;

	if (parse_install_config(argc, argv, &service, &path, &password_file))
	{
		if (!is_admin) nssm_exit(elevate(argc, argv, NSSM_MESSAGE_NOT_ADMINISTRATOR_CANNOT_INSTALL));
		create_messages();
		nssm_exit(config_install(service, path, password_file));
	}

	if (!is_admin) nssm_exit(elevate(argc, argv, NSSM_MESSAGE_NOT_ADMINISTRATOR_CANNOT_INSTALL));
	create_messages();
	nssm_exit(pre_install_service(argc - 2, argv + 2));
}

static void cmd_apply(int argc, TCHAR** argv)
{
	const TCHAR* service = 0;
	const TCHAR* path = 0;
	const TCHAR* password_file = 0;

	if (!parse_config_command(argc, argv, &service, &path, &password_file)) nssm_exit(usage(1));

	if (!is_admin) nssm_exit(elevate(argc, argv, NSSM_MESSAGE_NOT_ADMINISTRATOR_CANNOT_EDIT));
	create_messages();
	nssm_exit(config_apply(service, path, password_file));
}

static void cmd_diff(int argc, TCHAR** argv)
{
	const TCHAR* service = 0;
	const TCHAR* path = 0;
	const TCHAR* password_file = 0;

	if (!parse_config_command(argc, argv, &service, &path, &password_file)) nssm_exit(usage(1));

	nssm_exit(config_diff(service, path, password_file));
}

static void cmd_edit(int argc, TCHAR** argv)
{
	int ret = pre_edit_service(argc - 1, argv + 1);
	if (ret == 3 && !is_admin && argc == 3) nssm_exit(elevate(argc, argv, NSSM_MESSAGE_NOT_ADMINISTRATOR_CANNOT_EDIT));
	/* There might be a password here. */
	for (int i = 0; i < argc; i++) SecureZeroMemory(argv[i], _tcslen(argv[i]) * sizeof(TCHAR));
	nssm_exit(ret);
}

static void cmd_dump(int argc, TCHAR** argv)
{
	if (argc == 4 && !_tcscmp(argv[3], _T("--ini")))
	{
		nssm_exit(config_dump(argv[2]));
	}

	cmd_edit(argc, argv);
	nssm_exit(100);
}

static void cmd_list(int argc, TCHAR** argv)
{
	nssm_exit(list_nssm_services(argc - 2, argv + 2));
}

static void cmd_processes(int argc, TCHAR** argv)
{
	nssm_exit(service_process_tree(argc - 2, argv + 2));
}

static void cmd_remove(int argc, TCHAR** argv)
{
	if (!is_admin) nssm_exit(elevate(argc, argv, NSSM_MESSAGE_NOT_ADMINISTRATOR_CANNOT_REMOVE));
	nssm_exit(pre_remove_service(argc - 2, argv + 2));
}

/*
  Dispatch table for subcommands.  Each handler decides whether it needs
  elevation and calls nssm_exit() itself, so it never returns to the caller.
  Adding a new subcommand is a one-line change.
*/
static const struct
{
	const TCHAR* name;
	void (*handler)(int argc, TCHAR** argv);
}
commands[] =
{
	{ _T("start"),       cmd_start       },
	{ _T("stop"),        cmd_stop        },
	{ _T("restart"),     cmd_restart     },
	{ _T("pause"),       cmd_pause       },
	{ _T("continue"),    cmd_continue    },
	{ _T("status"),      cmd_status      },
	{ _T("statuscode"),  cmd_statuscode  },
	{ _T("rotate"),      cmd_rotate      },
	{ _T("install"),     cmd_install     },
	{ _T("apply"),       cmd_apply       },
	{ _T("diff"),        cmd_diff        },
	{ _T("edit"),        cmd_edit        },
	{ _T("get"),         cmd_edit        },
	{ _T("set"),         cmd_edit        },
	{ _T("reset"),       cmd_edit        },
	{ _T("unset"),       cmd_edit        },
	{ _T("dump"),        cmd_dump        },
	{ _T("list"),        cmd_list        },
	{ _T("processes"),   cmd_processes   },
	{ _T("remove"),      cmd_remove      },
	{ _T("delete"),      cmd_remove      },
	{ 0, 0 }
};

int _tmain(int argc, TCHAR** argv)
{
	if (check_console()) setup_utf8();

	/* Remember if we are admin */
	check_admin();

	/* Set up function pointers. */
	if (get_imports()) nssm_exit(111);

	/* Remember our path for later. */
	_sntprintf_s(imageargv0, _countof(imageargv0), _TRUNCATE, _T("%s"), argv[0]);
	PathQuoteSpaces(imageargv0);
	GetModuleFileName(0, unquoted_imagepath, _countof(unquoted_imagepath));
	GetModuleFileName(0, imagepath, _countof(imagepath));
	PathQuoteSpaces(imagepath);

	if (argc > 1)
	{
		if (is_version(argv[1]))
		{
			_tprintf(_T("%s %s %s %s\n"), NSSM, NSSM_VERSION, NSSM_CONFIGURATION, NSSM_DATE);
			nssm_exit(0);
		}

		for (int i = 0; commands[i].name; i++)
		{
			if (str_equiv(argv[1], commands[i].name))
			{
				commands[i].handler(argc, argv);
				/* handlers should call nssm_exit() themselves; fall-through is a bug. */
				nssm_exit(100);
			}
		}
	}

	/* Thread local storage for error message buffer */
	tls_index = TlsAlloc();

	/* Register messages */
	if (is_admin) create_messages();

	/*
	  Optimisation for Windows 2000:
	  When we're run from the command line the StartServiceCtrlDispatcher() call
	  will time out after a few seconds on Windows 2000.  On newer versions the
	  call returns instantly.  Check for stdin first and only try to call the
	  function if there's no input stream found.  Although it's possible that
	  we're running with input redirected it's much more likely that we're
	  actually running as a service.
	  This will save time when running with no arguments from a command prompt.
	*/
	if (!GetStdHandle(STD_INPUT_HANDLE))
	{
		/* Start service magic */
		SERVICE_TABLE_ENTRY table[] = { { NSSM, service_main }, { 0, 0 } };
		if (!StartServiceCtrlDispatcher(table))
		{
			unsigned long error = GetLastError();
			/* User probably ran nssm with no argument */
			if (error == ERROR_FAILED_SERVICE_CONTROLLER_CONNECT) nssm_exit(usage(1));
			log_event(EVENTLOG_ERROR_TYPE, NSSM_EVENT_DISPATCHER_FAILED, error_string(error), 0);
			nssm_exit(100);
		}
	}
	else nssm_exit(usage(1));

	/* And nothing more to do */
	nssm_exit(0);
}