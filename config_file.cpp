#include "nssm.h"
#include "config_file.h"
#include "ini.h"

extern settings_t settings[];
extern const TCHAR* exit_action_strings[];
extern const TCHAR* startup_strings[];
extern const TCHAR* priority_strings[];
extern const TCHAR* hook_event_strings[];
extern const TCHAR* hook_action_strings[];

/* settings.cpp keeps this private; the INI syntax uses the same spelling. */
#define NSSM_DEFAULT_STRING _T("Default")

/*
  The INI front-end is intentionally a compiler, not a second runtime.

  The service still reads its configuration from the registry, so every
  command that existed before this file was added keeps working unchanged.
  apply/diff only translate a text file into the same set_setting() calls
  that nssm set would make.
*/

typedef std::vector<tstring> tstrings;

struct desired_t
{
	const settings_t* setting;
	tstring sub;
	tstring value;
	unsigned long line;
};

typedef std::vector<desired_t> desired_list;

enum change_kind_t
{
	CHANGE_SCALAR,
	CHANGE_ENV,
	CHANGE_DEPS,
	CHANGE_EXIT,
	CHANGE_HOOK
};

struct change_t
{
	change_kind_t kind;
	const settings_t* setting;
	tstring sub;
	tstring old_value;
	tstring new_value;
	bool has_old;
	bool has_new;
	tstrings old_lines;
	tstrings new_lines;
};

typedef std::vector<change_t> change_list;

/* ------------------------------------------------------------------ */
/* Small helpers                                                      */
/* ------------------------------------------------------------------ */

static bool is_multi_setting(const settings_t* setting)
{
	return (setting->additional & ADDITIONAL_CRLF) != 0;
}

static bool is_env_setting(const settings_t* setting)
{
	return str_equiv(setting->name, NSSM_REG_ENV) || str_equiv(setting->name, NSSM_REG_ENV_EXTRA) || str_equiv(setting->name, NSSM_NATIVE_ENVIRONMENT);
}

static bool is_dependency_setting(const settings_t* setting)
{
	return str_equiv(setting->name, NSSM_NATIVE_DEPENDONSERVICE) || str_equiv(setting->name, NSSM_NATIVE_DEPENDONGROUP);
}

static bool is_exit_setting(const settings_t* setting)
{
	return str_equiv(setting->name, NSSM_REG_EXIT) != 0;
}

static bool is_hook_setting(const settings_t* setting)
{
	return str_equiv(setting->name, NSSM_REG_HOOK) != 0;
}

static bool is_path_setting(const TCHAR* name)
{
	return str_equiv(name, NSSM_REG_EXE) || str_equiv(name, NSSM_REG_DIR) || str_equiv(name, NSSM_REG_STDOUT) || str_equiv(name, NSSM_REG_STDERR) || str_equiv(name, NSSM_REG_STDIN);
}

static bool is_case_insensitive_setting(const TCHAR* name)
{
	return is_path_setting(name) || str_equiv(name, NSSM_NATIVE_DISPLAYNAME) || str_equiv(name, NSSM_NATIVE_OBJECTNAME) || str_equiv(name, NSSM_NATIVE_STARTUP) || str_equiv(name, NSSM_REG_PRIORITY);
}

static settings_t* find_setting(const TCHAR* name)
{
	for (int i = 0; settings[i].name; i++)
	{
		if (str_equiv(settings[i].name, name)) return &settings[i];
	}
	return 0;
}

static const TCHAR* canonical_from_table(const TCHAR* const* table, const TCHAR* value)
{
	for (int i = 0; table[i]; i++)
	{
		if (str_equiv(table[i], value)) return table[i];
	}
	return 0;
}

static bool has_env_var(const TCHAR* s)
{
	const TCHAR* p = _tcschr(s, _T('%'));
	while (p)
	{
		p++;
		const TCHAR* end = _tcschr(p, _T('%'));
		if (end && end > p) return true;
		if (!end) break;
		p = end + 1;
	}
	return false;
}

static void split_lines(const tstring& block, tstrings& lines)
{
	lines.clear();
	size_t start = 0;
	while (start <= block.size())
	{
		size_t end = block.find(_T('\n'), start);
		tstring line = (end == tstring::npos) ? block.substr(start) : block.substr(start, end - start);
		if (!line.empty() && line[line.size() - 1] == _T('\r')) line.erase(line.size() - 1);
		if (!line.empty() || end != tstring::npos) lines.push_back(line);
		if (end == tstring::npos) break;
		start = end + 1;
	}
	while (!lines.empty() && lines.back().empty()) lines.pop_back();
}

static tstring join_lines(const tstrings& lines)
{
	tstring block;
	for (size_t i = 0; i < lines.size(); i++)
	{
		if (i) block += _T("\r\n");
		block += lines[i];
	}
	return block;
}

static bool contains_nocase(const tstrings& lines, const tstring& line)
{
	for (size_t i = 0; i < lines.size(); i++)
	{
		if (!_tcsicmp(lines[i].c_str(), line.c_str())) return true;
	}
	return false;
}

static bool contains_exact(const tstrings& lines, const tstring& line)
{
	for (size_t i = 0; i < lines.size(); i++)
	{
		if (!_tcscmp(lines[i].c_str(), line.c_str())) return true;
	}
	return false;
}

static bool same_set_nocase(const tstrings& a, const tstrings& b)
{
	if (a.size() != b.size()) return false;
	for (size_t i = 0; i < a.size(); i++)
	{
		if (!contains_nocase(b, a[i])) return false;
	}
	return true;
}

static bool value_equal(const settings_t* setting, const tstring& a, const tstring& b)
{
	/* LocalSystem/LocalService/NetworkService have canonical and short
	   spellings.  Compare the canonical form so "LocalService" does not
	   look like drift against "NT AUTHORITY\LocalService" forever. */
	if (str_equiv(setting->name, NSSM_NATIVE_OBJECTNAME))
	{
		const TCHAR* well_known_a = well_known_username(a.c_str());
		const TCHAR* well_known_b = well_known_username(b.c_str());
		if (well_known_a && well_known_b) return str_equiv(well_known_a, well_known_b) != 0;
	}

	if (is_case_insensitive_setting(setting->name)) return !_tcsicmp(a.c_str(), b.c_str());
	return !_tcscmp(a.c_str(), b.c_str());
}

static bool is_default_value(const settings_t* setting, const tstring& value)
{
	if (setting->type == REG_DWORD)
	{
		unsigned long number;
		if (str_number(value.c_str(), &number)) return false;
		return number == PtrToUlong(setting->default_value);
	}

	const TCHAR* default_value = (const TCHAR*)setting->default_value;
	if (!default_value) default_value = _T("");
	return !_tcsicmp(value.c_str(), default_value);
}

static bool resolve_relative_path(const TCHAR* dir, const TCHAR* value, tstring& out)
{
	out = value;
	if (!value[0]) return true;
	if (has_env_var(value)) return true;
	if (!PathIsRelative(value)) return true;

	/* "C:foo" is relative to the current directory on drive C.  Let Windows
	   resolve it rather than prefixing it with the INI directory. */
	if (value[0] && value[1] == _T(':')) return true;

	TCHAR combined[PATH_LENGTH];
	if (_sntprintf_s(combined, _countof(combined), _TRUNCATE, _T("%s%s"), dir, value) < 0) return false;

	TCHAR full[PATH_LENGTH];
	if (GetFullPathName(combined, _countof(full), full, NULL)) out = full;
	else out = combined;
	return true;
}

/* ------------------------------------------------------------------ */
/* Parsing the desired state                                          */
/* ------------------------------------------------------------------ */

static const desired_t* find_desired(const desired_list& desired, const TCHAR* name, const TCHAR* sub)
{
	for (size_t i = 0; i < desired.size(); i++)
	{
		if (!str_equiv(desired[i].setting->name, name)) continue;
		if (sub && sub[0])
		{
			if (desired[i].sub.empty() || _tcsicmp(desired[i].sub.c_str(), sub)) continue;
		}
		else if (!desired[i].sub.empty()) continue;
		return &desired[i];
	}
	return 0;
}

static int load_desired(const ini_file_t& file, desired_list& desired, tstring& service_name)
{
	for (size_t i = 0; i < file.count; i++)
	{
		const ini_entry_t& entry = file.entries[i];
		tstring key(entry.key);
		size_t dot = key.find(_T('.'));
		tstring base = (dot == tstring::npos) ? key : key.substr(0, dot);
		tstring sub = (dot == tstring::npos) ? tstring() : key.substr(dot + 1);

		if (str_equiv(base.c_str(), NSSM_NATIVE_NAME))
		{
			if (!sub.empty())
			{
				_ftprintf(stderr, _T("%s: line %lu: %s does not take a subparameter\n"), file.path, entry.line, NSSM_NATIVE_NAME);
				return 1;
			}
			if (service_name.size())
			{
				_ftprintf(stderr, _T("%s: line %lu: duplicate %s\n"), file.path, entry.line, NSSM_NATIVE_NAME);
				return 1;
			}
			if (!entry.value[0])
			{
				_ftprintf(stderr, _T("%s: line %lu: %s must not be empty\n"), file.path, entry.line, NSSM_NATIVE_NAME);
				return 1;
			}
			service_name = entry.value;
			continue;
		}

		settings_t* setting = find_setting(base.c_str());
		if (!setting)
		{
			_ftprintf(stderr, _T("%s: line %lu: unknown parameter '%s'\n"), file.path, entry.line, base.c_str());
			return 1;
		}

		if (is_exit_setting(setting))
		{
			if (sub.empty())
			{
				_ftprintf(stderr, _T("%s: line %lu: %s requires a subparameter, e.g. %s.Default\n"), file.path, entry.line, setting->name, setting->name);
				return 1;
			}
			if (!str_equiv(sub.c_str(), NSSM_DEFAULT_STRING))
			{
				unsigned long code;
				if (str_number(sub.c_str(), &code))
				{
					_ftprintf(stderr, _T("%s: line %lu: %s must be Default or an exit code\n"), file.path, entry.line, setting->name);
					return 1;
				}
				TCHAR canonical[32];
				_sntprintf_s(canonical, _countof(canonical), _TRUNCATE, _T("%lu"), code);
				sub = canonical;
			}
			else sub = NSSM_DEFAULT_STRING;

			const TCHAR* action = canonical_from_table(exit_action_strings, entry.value);
			if (!action)
			{
				_ftprintf(stderr, _T("%s: line %lu: invalid exit action '%s'\n"), file.path, entry.line, entry.value);
				return 1;
			}
			if (find_desired(desired, setting->name, sub.c_str()))
			{
				_ftprintf(stderr, _T("%s: line %lu: duplicate %s.%s\n"), file.path, entry.line, setting->name, sub.c_str());
				return 1;
			}
			desired_t item;
			item.setting = setting;
			item.sub = sub;
			item.value = action;
			item.line = entry.line;
			desired.push_back(item);
			continue;
		}

		if (is_hook_setting(setting))
		{
			if (sub.empty())
			{
				_ftprintf(stderr, _T("%s: line %lu: %s requires a subparameter, e.g. %s.Start/Pre\n"), file.path, entry.line, setting->name, setting->name);
				return 1;
			}
			size_t slash = sub.find(_T('/'));
			if (slash == tstring::npos)
			{
				_ftprintf(stderr, _T("%s: line %lu: %s subparameter must look like Event/Action\n"), file.path, entry.line, setting->name);
				return 1;
			}
			tstring event = sub.substr(0, slash);
			tstring action = sub.substr(slash + 1);
			if (!valid_hook_name(event.c_str(), action.c_str(), false))
			{
				_ftprintf(stderr, _T("%s: line %lu: invalid hook name '%s'\n"), file.path, entry.line, sub.c_str());
				return 1;
			}
			if (!entry.value[0])
			{
				_ftprintf(stderr, _T("%s: line %lu: hook command must not be empty; delete the line to remove it\n"), file.path, entry.line);
				return 1;
			}
			if (find_desired(desired, setting->name, sub.c_str()))
			{
				_ftprintf(stderr, _T("%s: line %lu: duplicate %s.%s\n"), file.path, entry.line, setting->name, sub.c_str());
				return 1;
			}
			desired_t item;
			item.setting = setting;
			item.sub = sub;
			item.value = entry.value;
			item.line = entry.line;
			desired.push_back(item);
			continue;
		}

		if (!sub.empty())
		{
			_ftprintf(stderr, _T("%s: line %lu: %s does not take a subparameter\n"), file.path, entry.line, setting->name);
			return 1;
		}

		if (is_dependency_setting(setting))
		{
			if (!entry.value[0])
			{
				_ftprintf(stderr, _T("%s: line %lu: dependency name must not be empty\n"), file.path, entry.line);
				return 1;
			}
			desired_t item;
			item.setting = setting;
			item.value = entry.value;
			item.line = entry.line;
			desired.push_back(item);
			continue;
		}

		if (is_multi_setting(setting))
		{
			/* An empty native Environment= clears the service environment.
			   AppEnvironment/AppEnvironmentExtra are cleared by omitting them
			   (they are owned by the file), so an empty line there is a typo. */
			if (!entry.value[0] && !str_equiv(setting->name, NSSM_NATIVE_ENVIRONMENT))
			{
				_ftprintf(stderr, _T("%s: line %lu: %s must not be empty\n"), file.path, entry.line, setting->name);
				return 1;
			}
			desired_t item;
			item.setting = setting;
			item.value = entry.value;
			item.line = entry.line;
			desired.push_back(item);
			continue;
		}

		if (find_desired(desired, setting->name, 0))
		{
			_ftprintf(stderr, _T("%s: line %lu: duplicate %s\n"), file.path, entry.line, setting->name);
			return 1;
		}

		tstring value = entry.value;
		if (setting->type == REG_DWORD && value.size())
		{
			unsigned long number;
			if (str_number(value.c_str(), &number))
			{
				_ftprintf(stderr, _T("%s: line %lu: %s must be a number\n"), file.path, entry.line, setting->name);
				return 1;
			}
			TCHAR canonical[32];
			_sntprintf_s(canonical, _countof(canonical), _TRUNCATE, _T("%lu"), number);
			value = canonical;
		}
		else if (str_equiv(setting->name, NSSM_NATIVE_STARTUP))
		{
			const TCHAR* startup = canonical_from_table(startup_strings, value.c_str());
			if (!startup)
			{
				_ftprintf(stderr, _T("%s: line %lu: invalid startup type '%s'\n"), file.path, entry.line, value.c_str());
				return 1;
			}
			value = startup;
		}
		else if (str_equiv(setting->name, NSSM_REG_PRIORITY))
		{
			const TCHAR* priority = canonical_from_table(priority_strings, value.c_str());
			if (!priority)
			{
				_ftprintf(stderr, _T("%s: line %lu: invalid priority '%s'\n"), file.path, entry.line, value.c_str());
				return 1;
			}
			value = priority;
		}
		else if (str_equiv(setting->name, NSSM_REG_AFFINITY) && value.size())
		{
			if (!str_equiv(value.c_str(), _T("All")))
			{
				__int64 mask;
				if (affinity_string_to_mask((TCHAR*)value.c_str(), &mask))
				{
					_ftprintf(stderr, _T("%s: line %lu: invalid affinity '%s'\n"), file.path, entry.line, value.c_str());
					return 1;
				}
			}
		}
		else if (str_equiv(setting->name, NSSM_NATIVE_DISPLAYNAME))
		{
			if (!value.size())
			{
				_ftprintf(stderr, _T("%s: line %lu: %s must not be empty\n"), file.path, entry.line, setting->name);
				return 1;
			}
		}
		else if (str_equiv(setting->name, NSSM_NATIVE_OBJECTNAME))
		{
			if (!value.size())
			{
				_ftprintf(stderr, _T("%s: line %lu: %s must not be empty\n"), file.path, entry.line, setting->name);
				return 1;
			}
		}

		if (is_path_setting(setting->name))
		{
			tstring resolved;
			if (!resolve_relative_path(file.dir, value.c_str(), resolved))
			{
				_ftprintf(stderr, _T("%s: line %lu: path is too long\n"), file.path, entry.line);
				return 1;
			}
			value = resolved;
		}

		desired_t item;
		item.setting = setting;
		item.value = value;
		item.line = entry.line;
		desired.push_back(item);
	}

	if (!find_desired(desired, NSSM_REG_EXE, 0))
	{
		_ftprintf(stderr, _T("%s: %s is required\n"), file.path, NSSM_REG_EXE);
		return 1;
	}
	if (!find_desired(desired, NSSM_REG_EXE, 0)->value.size())
	{
		_ftprintf(stderr, _T("%s: %s must not be empty\n"), file.path, NSSM_REG_EXE);
		return 1;
	}

	return 0;
}

/* ------------------------------------------------------------------ */
/* Reading the current state                                          */
/* ------------------------------------------------------------------ */

static int get_current(const tstring& service_name, SC_HANDLE handle, HKEY key, const settings_t* setting, const TCHAR* sub, tstring& value, bool& present)
{
	value_t current;
	ZeroMemory(&current, sizeof(current));

	int ret;
	if (setting->native) ret = get_setting(service_name.c_str(), handle, (settings_t*)setting, &current, sub);
	else ret = get_setting(service_name.c_str(), key, (settings_t*)setting, &current, sub);

	if (ret < 0) return 1;

	if (setting->type == REG_DWORD)
	{
		TCHAR buffer[32];
		_sntprintf_s(buffer, _countof(buffer), _TRUNCATE, _T("%lu"), current.numeric);
		value = buffer;
	}
	else
	{
		value = current.string ? current.string : _T("");
		if (current.string && current.string != (TCHAR*)setting->default_value) HeapFree(GetProcessHeap(), 0, current.string);
	}

	present = (ret == 1);
	return 0;
}

static int enumerate_exit_actions(const TCHAR* service_name, tstrings& names, tstrings& actions)
{
	names.clear();
	actions.clear();

	HKEY key = open_registry(service_name, NSSM_REG_EXIT, KEY_READ, false);
	if (!key) return 0;
	RegistryKeyGuard guard(key);

	TCHAR name[128];
	TCHAR action[ACTION_LEN];
	unsigned long index = 0;
	while (true)
	{
		unsigned long namelen = _countof(name);
		unsigned long actionlen = sizeof(action);
		unsigned long type = 0;
		long error = RegEnumValue(key, index++, name, &namelen, 0, &type, (unsigned char*)action, &actionlen);
		if (error == ERROR_NO_MORE_ITEMS) break;
		if (error != ERROR_SUCCESS) continue;

		if (type != REG_SZ || actionlen < sizeof(TCHAR) || actionlen > sizeof(action)) continue;
		if (namelen >= _countof(name)) continue;
		name[namelen] = _T('\0');
		action[actionlen / sizeof(TCHAR) - 1] = _T('\0');

		names.push_back(name[0] ? name : NSSM_DEFAULT_STRING);
		actions.push_back(action);
	}

	return 0;
}

static int enumerate_hooks(const TCHAR* service_name, tstrings& names, tstrings& commands)
{
	names.clear();
	commands.clear();

	for (int i = 0; hook_event_strings[i]; i++)
	{
		for (int j = 0; hook_action_strings[j]; j++)
		{
			const TCHAR* event = hook_event_strings[i];
			const TCHAR* action = hook_action_strings[j];
			if (!valid_hook_name(event, action, true)) continue;

			TCHAR command[CMD_LENGTH];
			if (get_hook(service_name, event, action, command, _countof(command))) continue;
			if (!command[0]) continue;

			TCHAR name[HOOK_NAME_LENGTH];
			_sntprintf_s(name, _countof(name), _TRUNCATE, _T("%s/%s"), event, action);
			names.push_back(name);
			commands.push_back(command);
		}
	}

	return 0;
}

static int get_dependencies(const tstring& service_name, SC_HANDLE handle, tstrings& services, tstrings& groups)
{
	services.clear();
	groups.clear();

	tbuffer dependencies;
	if (get_service_dependencies(service_name.c_str(), handle, dependencies)) return 1;

	for (size_t i = 0; i < dependencies.size(); i++)
	{
		const TCHAR* s = &dependencies[i];
		if (!s[0]) break;
		if (s[0] == SC_GROUP_IDENTIFIER) groups.push_back(s + 1);
		else services.push_back(s);
		while (i < dependencies.size() && dependencies[i]) i++;
	}

	return 0;
}

/* ------------------------------------------------------------------ */
/* Computing changes                                                  */
/* ------------------------------------------------------------------ */

static void add_scalar_change(change_list& changes, const settings_t* setting, const tstring& sub, const tstring& old_value, bool has_old, const tstring& new_value, bool has_new)
{
	change_t change;
	change.kind = CHANGE_SCALAR;
	change.setting = setting;
	change.sub = sub;
	change.old_value = old_value;
	change.new_value = new_value;
	change.has_old = has_old;
	change.has_new = has_new;
	changes.push_back(change);
}

static int compute_changes(const tstring& service_name, SC_HANDLE handle, HKEY key, const desired_list& desired, change_list& changes)
{
	/* Application first: it is the one setting that must always be present. */
	const desired_t* application = find_desired(desired, NSSM_REG_EXE, 0);
	tstring current;
	bool present = false;
	if (get_current(service_name, handle, key, application->setting, 0, current, present)) return 1;
	if (!present) return 1;
	if (!value_equal(application->setting, current, application->value))
	{
		add_scalar_change(changes, application->setting, tstring(), current, true, application->value, true);
	}

	for (int i = 0; settings[i].name; i++)
	{
		const settings_t* setting = &settings[i];
		if (setting->native) continue;
		if (is_exit_setting(setting) || is_hook_setting(setting)) continue;
		if (is_dependency_setting(setting)) continue;
		if (is_env_setting(setting)) continue;
		if (str_equiv(setting->name, NSSM_REG_EXE)) continue;

		const desired_t* wanted = find_desired(desired, setting->name, 0);
		if (wanted)
		{
			tstring old_value;
			bool has_old = false;
			if (get_current(service_name, handle, key, setting, 0, old_value, has_old)) return 1;
			/*
			  Compare against the default value even when the registry value is
			  absent: "AppKillProcessTree=1" must not be reported as drift just
			  because 1 is also the built-in default.
			*/
			if (!value_equal(setting, old_value, wanted->value))
			{
				bool wanted_present = !wanted->value.empty();
				add_scalar_change(changes, setting, tstring(), old_value, has_old, wanted->value, wanted_present);
			}
		}
		else
		{
			tstring old_value;
			bool has_old = false;
			if (get_current(service_name, handle, key, setting, 0, old_value, has_old)) return 1;
			if (has_old && !is_default_value(setting, old_value)) add_scalar_change(changes, setting, tstring(), old_value, true, tstring(), false);
		}
	}

	/* Environment blocks. */
	for (int i = 0; settings[i].name; i++)
	{
		const settings_t* setting = &settings[i];
		if (!is_env_setting(setting)) continue;

		bool mentioned = false;
		tstrings wanted;
		for (size_t j = 0; j < desired.size(); j++)
		{
			if (!str_equiv(desired[j].setting->name, setting->name)) continue;
			mentioned = true;
			if (!desired[j].value.empty()) wanted.push_back(desired[j].value);
		}

		if (setting->native && !mentioned)
		{
			/* Native Environment is left alone unless the file mentions it. */
			continue;
		}

		tstring old_block;
		bool has_old = false;
		if (get_current(service_name, handle, key, setting, 0, old_block, has_old)) return 1;

		tstrings old_lines;
		if (has_old) split_lines(old_block, old_lines);
		if (old_lines == wanted) continue;

		change_t change;
		change.kind = CHANGE_ENV;
		change.setting = setting;
		change.old_value = old_block;
		change.new_value = join_lines(wanted);
		change.has_old = has_old;
		change.has_new = !wanted.empty();
		change.old_lines = old_lines;
		change.new_lines = wanted;
		changes.push_back(change);
	}

	/* Dependencies. */
	{
		tstrings wanted_services;
		tstrings wanted_groups;
		for (size_t i = 0; i < desired.size(); i++)
		{
			if (str_equiv(desired[i].setting->name, NSSM_NATIVE_DEPENDONSERVICE)) wanted_services.push_back(desired[i].value);
			else if (str_equiv(desired[i].setting->name, NSSM_NATIVE_DEPENDONGROUP)) wanted_groups.push_back(desired[i].value);
		}

		tstrings current_services;
		tstrings current_groups;
		if (get_dependencies(service_name, handle, current_services, current_groups)) return 1;

		if (!same_set_nocase(wanted_services, current_services) || !same_set_nocase(wanted_groups, current_groups))
		{
			change_t change;
			change.kind = CHANGE_DEPS;
			change.setting = find_setting(NSSM_NATIVE_DEPENDONSERVICE);
			change.has_old = !current_services.empty() || !current_groups.empty();
			change.has_new = !wanted_services.empty() || !wanted_groups.empty();
			for (size_t i = 0; i < current_services.size(); i++) change.old_lines.push_back(tstring(_T("service:")) + current_services[i]);
			for (size_t i = 0; i < current_groups.size(); i++) change.old_lines.push_back(tstring(_T("group:")) + current_groups[i]);
			for (size_t i = 0; i < wanted_services.size(); i++) change.new_lines.push_back(tstring(_T("service:")) + wanted_services[i]);
			for (size_t i = 0; i < wanted_groups.size(); i++) change.new_lines.push_back(tstring(_T("group:")) + wanted_groups[i]);
			changes.push_back(change);
		}
	}

	/* Exit actions. */
	{
		tstrings current_names;
		tstrings current_actions;
		if (enumerate_exit_actions(service_name.c_str(), current_names, current_actions)) return 1;

		const settings_t* setting = find_setting(NSSM_REG_EXIT);

		for (size_t i = 0; i < current_names.size(); i++)
		{
			const desired_t* wanted = find_desired(desired, setting->name, current_names[i].c_str());
			if (wanted)
			{
				if (_tcsicmp(wanted->value.c_str(), current_actions[i].c_str()))
				{
					add_scalar_change(changes, setting, current_names[i], current_actions[i], true, wanted->value, true);
				}
			}
			else if (str_equiv(current_names[i].c_str(), NSSM_DEFAULT_STRING) && !_tcsicmp(current_actions[i].c_str(), exit_action_strings[NSSM_EXIT_RESTART]))
			{
				/* Restart is the built-in default; no explicit value is needed. */
			}
			else
			{
				add_scalar_change(changes, setting, current_names[i], current_actions[i], true, tstring(), false);
			}
		}

		for (size_t i = 0; i < desired.size(); i++)
		{
			if (!str_equiv(desired[i].setting->name, setting->name)) continue;
			bool found = false;
			for (size_t j = 0; j < current_names.size(); j++)
			{
				if (!_tcsicmp(current_names[j].c_str(), desired[i].sub.c_str())) { found = true; break; }
			}
			if (found) continue;
			if (str_equiv(desired[i].sub.c_str(), NSSM_DEFAULT_STRING) && !_tcsicmp(desired[i].value.c_str(), exit_action_strings[NSSM_EXIT_RESTART])) continue;
			add_scalar_change(changes, setting, desired[i].sub, tstring(), false, desired[i].value, true);
		}
	}

	/* Hooks. */
	{
		tstrings current_names;
		tstrings current_commands;
		if (enumerate_hooks(service_name.c_str(), current_names, current_commands)) return 1;

		const settings_t* setting = find_setting(NSSM_REG_HOOK);

		for (size_t i = 0; i < current_names.size(); i++)
		{
			const desired_t* wanted = find_desired(desired, setting->name, current_names[i].c_str());
			if (wanted)
			{
				if (_tcscmp(wanted->value.c_str(), current_commands[i].c_str()))
				{
					add_scalar_change(changes, setting, current_names[i], current_commands[i], true, wanted->value, true);
				}
			}
			else add_scalar_change(changes, setting, current_names[i], current_commands[i], true, tstring(), false);
		}

		for (size_t i = 0; i < desired.size(); i++)
		{
			if (!str_equiv(desired[i].setting->name, setting->name)) continue;
			bool found = false;
			for (size_t j = 0; j < current_names.size(); j++)
			{
				if (!_tcsicmp(current_names[j].c_str(), desired[i].sub.c_str())) { found = true; break; }
			}
			if (!found) add_scalar_change(changes, setting, desired[i].sub, tstring(), false, desired[i].value, true);
		}
	}

	/* Native settings mentioned explicitly in the file. */
	for (int i = 0; settings[i].name; i++)
	{
		const settings_t* setting = &settings[i];
		if (!setting->native) continue;
		if (str_equiv(setting->name, NSSM_NATIVE_NAME) || str_equiv(setting->name, NSSM_NATIVE_IMAGEPATH)) continue;
		if (str_equiv(setting->name, NSSM_NATIVE_DEPENDONSERVICE) || str_equiv(setting->name, NSSM_NATIVE_DEPENDONGROUP)) continue;
		if (str_equiv(setting->name, NSSM_NATIVE_ENVIRONMENT)) continue;

		const desired_t* wanted = find_desired(desired, setting->name, 0);
		if (!wanted) continue;

		tstring old_value;
		bool has_old = false;
		if (get_current(service_name, handle, key, setting, 0, old_value, has_old)) return 1;
		if (!value_equal(setting, old_value, wanted->value))
		{
			bool wanted_present = !wanted->value.empty();
			add_scalar_change(changes, setting, tstring(), old_value, has_old, wanted->value, wanted_present);
		}
	}

	return 0;
}

/* ------------------------------------------------------------------ */
/* Printing and applying changes                                      */
/* ------------------------------------------------------------------ */

static tstring display_name(const change_t& change)
{
	tstring name = change.setting->name;
	if (!change.sub.empty())
	{
		name += _T('.');
		name += change.sub;
	}
	return name;
}

static void print_change(const change_t& change)
{
	tstring name = (change.kind == CHANGE_DEPS) ? tstring(_T("Dependencies")) : display_name(change);

	if (change.kind == CHANGE_ENV || change.kind == CHANGE_DEPS)
	{
		if (!change.has_new)
		{
			_tprintf(_T("- %s\n"), name.c_str());
			for (size_t i = 0; i < change.old_lines.size(); i++) _tprintf(_T("    - %s\n"), change.old_lines[i].c_str());
			return;
		}

		bool exact = (change.kind == CHANGE_ENV);
		_tprintf(_T("~ %s\n"), name.c_str());
		for (size_t i = 0; i < change.old_lines.size(); i++)
		{
			bool found = exact ? contains_exact(change.new_lines, change.old_lines[i]) : contains_nocase(change.new_lines, change.old_lines[i]);
			if (!found) _tprintf(_T("    - %s\n"), change.old_lines[i].c_str());
		}
		for (size_t i = 0; i < change.new_lines.size(); i++)
		{
			bool found = exact ? contains_exact(change.old_lines, change.new_lines[i]) : contains_nocase(change.old_lines, change.new_lines[i]);
			if (!found) _tprintf(_T("    + %s\n"), change.new_lines[i].c_str());
		}
		return;
	}

	if (!change.has_old) _tprintf(_T("+ %s=%s\n"), name.c_str(), change.new_value.c_str());
	else if (!change.has_new) _tprintf(_T("- %s=%s\n"), name.c_str(), change.old_value.c_str());
	else _tprintf(_T("~ %s: %s -> %s\n"), name.c_str(), change.old_value.c_str(), change.new_value.c_str());
}

static int execute_scalar(const tstring& service_name, SC_HANDLE handle, HKEY key, const change_t& change, const tstring& password)
{
	const settings_t* setting = change.setting;

	if (str_equiv(setting->name, NSSM_NATIVE_OBJECTNAME) && change.has_new)
	{
		const TCHAR* well_known = well_known_username(change.new_value.c_str());
		bool virtual_account = is_virtual_account(service_name.c_str(), change.new_value.c_str()) != 0;
		TCHAR* mutable_password = 0;
		tbuffer buffer;

		const TCHAR* additional = change.new_value.c_str();
		value_t value;
		ZeroMemory(&value, sizeof(value));

		if (!well_known && !virtual_account)
		{
			if (!password.size())
			{
				_ftprintf(stderr, _T("nssm: %s requires a password for account '%s'; use --password-file or set NSSM_PASSWORD\n"), setting->name, change.new_value.c_str());
				return 1;
			}
			buffer.assign(password.begin(), password.end());
			buffer.push_back(_T('\0'));
			mutable_password = &buffer[0];
			value.string = mutable_password;
		}

		int ret = setting->set(service_name.c_str(), (void*)handle, setting->name, setting->default_value, &value, additional);
		if (mutable_password) SecureZeroMemory(mutable_password, buffer.size() * sizeof(TCHAR));
		return (ret < 0) ? 1 : 0;
	}

	value_t value;
	ZeroMemory(&value, sizeof(value));
	tbuffer buffer;
	if (change.has_new)
	{
		buffer.assign(change.new_value.begin(), change.new_value.end());
		buffer.push_back(_T('\0'));
		value.string = &buffer[0];
	}

	void* param = setting->native ? (void*)handle : (void*)key;
	int ret = setting->set(service_name.c_str(), param, setting->name, setting->default_value, &value, change.sub.empty() ? 0 : change.sub.c_str());
	return (ret < 0) ? 1 : 0;
}

static int execute_env(const tstring& service_name, SC_HANDLE handle, HKEY key, const change_t& change)
{
	value_t value;
	ZeroMemory(&value, sizeof(value));
	tbuffer buffer;
	if (change.has_new)
	{
		buffer.assign(change.new_value.begin(), change.new_value.end());
		buffer.push_back(_T('\0'));
		value.string = &buffer[0];
	}

	void* param = change.setting->native ? (void*)handle : (void*)key;
	int ret = change.setting->set(service_name.c_str(), param, change.setting->name, change.setting->default_value, &value, 0);
	return (ret < 0) ? 1 : 0;
}

static int execute_dependencies(const tstring& service_name, SC_HANDLE handle, const change_t& change)
{
	if (change.new_lines.empty())
	{
		/* An empty double-NUL list clears every dependency; NULL would mean
		   "leave the dependency list alone" to ChangeServiceConfig(). */
		TCHAR none[2] = { _T('\0'), _T('\0') };
		if (!ChangeServiceConfig(handle, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, 0, 0, 0, none, 0, 0, 0))
		{
			_ftprintf(stderr, _T("nssm: cannot clear dependencies for '%s': %s\n"), service_name.c_str(), error_string(GetLastError()));
			return 1;
		}
		return 0;
	}

	tbuffer buffer;
	for (size_t i = 0; i < change.new_lines.size(); i++)
	{
		const tstring& line = change.new_lines[i];
		if (!_tcsncmp(line.c_str(), _T("group:"), 6))
		{
			buffer.push_back(SC_GROUP_IDENTIFIER);
			buffer.insert(buffer.end(), line.begin() + 6, line.end());
		}
		else if (!_tcsncmp(line.c_str(), _T("service:"), 8)) buffer.insert(buffer.end(), line.begin() + 8, line.end());
		else buffer.insert(buffer.end(), line.begin(), line.end());
		buffer.push_back(_T('\0'));
	}
	buffer.push_back(_T('\0'));

	if (set_service_dependencies(service_name.c_str(), handle, &buffer[0])) return 1;
	return 0;
}

static int apply_changes(const tstring& service_name, SC_HANDLE handle, HKEY key, const change_list& changes, const tstring& password)
{
	int errors = 0;

	/* Application first. */
	for (size_t i = 0; i < changes.size(); i++)
	{
		if (changes[i].kind == CHANGE_SCALAR && str_equiv(changes[i].setting->name, NSSM_REG_EXE))
		{
			print_change(changes[i]);
			/* Everything else is meaningless if the executable cannot be set. */
			if (execute_scalar(service_name, handle, key, changes[i], password)) return 1;
		}
	}

	for (size_t i = 0; i < changes.size(); i++)
	{
		const change_t& change = changes[i];
		if (change.kind != CHANGE_SCALAR) continue;
		if (str_equiv(change.setting->name, NSSM_REG_EXE)) continue;
		if (str_equiv(change.setting->name, NSSM_NATIVE_OBJECTNAME)) continue;
		if (change.setting->native) continue;
		print_change(change);
		if (execute_scalar(service_name, handle, key, change, password)) errors++;
	}

	for (size_t i = 0; i < changes.size(); i++)
	{
		const change_t& change = changes[i];
		if (change.kind != CHANGE_SCALAR || !change.setting->native) continue;
		if (str_equiv(change.setting->name, NSSM_NATIVE_OBJECTNAME)) continue;
		print_change(change);
		if (execute_scalar(service_name, handle, key, change, password)) errors++;
	}

	for (size_t i = 0; i < changes.size(); i++)
	{
		if (changes[i].kind != CHANGE_ENV) continue;
		print_change(changes[i]);
		if (execute_env(service_name, handle, key, changes[i])) errors++;
	}

	for (size_t i = 0; i < changes.size(); i++)
	{
		if (changes[i].kind != CHANGE_DEPS) continue;
		print_change(changes[i]);
		if (execute_dependencies(service_name, handle, changes[i])) errors++;
	}

	for (size_t i = 0; i < changes.size(); i++)
	{
		if (changes[i].kind != CHANGE_EXIT && changes[i].kind != CHANGE_HOOK) continue;
		print_change(changes[i]);
		if (execute_scalar(service_name, handle, key, changes[i], password)) errors++;
	}

	for (size_t i = 0; i < changes.size(); i++)
	{
		const change_t& change = changes[i];
		if (change.kind != CHANGE_SCALAR || !str_equiv(change.setting->name, NSSM_NATIVE_OBJECTNAME)) continue;
		print_change(change);
		if (execute_scalar(service_name, handle, key, change, password)) errors++;
	}

	return errors ? 1 : 0;
}

/* ------------------------------------------------------------------ */
/* Service plumbing                                                   */
/* ------------------------------------------------------------------ */

static bool service_exists(SC_HANDLE manager, const TCHAR* name)
{
	ScHandleGuard service(OpenService(manager, name, SERVICE_QUERY_CONFIG));
	return service ? true : false;
}

static bool objectname_needs_password(const TCHAR* service_name, const tstring& account)
{
	if (account.empty()) return false;
	if (well_known_username(account.c_str())) return false;
	if (is_virtual_account(service_name, account.c_str())) return false;
	return true;
}

static int open_config_key(const TCHAR* service_name, REGSAM access, HKEY* key, bool must_exist)
{
	HKEY raw = open_registry(service_name, 0, access, must_exist);
	if (!raw) return 1;
	*key = raw;
	return 0;
}

static int canonical_service_name(SC_HANDLE manager, const TCHAR* name, tstring& canonical)
{
	canonical = name;

	ScHandleGuard service(OpenService(manager, name, SERVICE_QUERY_CONFIG));
	if (!service) return 1;

	QUERY_SERVICE_CONFIG* config = query_service_config(name, service);
	if (!config) return 1;

	tstring display = config->lpDisplayName ? config->lpDisplayName : _T("");
	HeapFree(GetProcessHeap(), 0, config);

	TCHAR buffer[SERVICE_NAME_LENGTH];
	DWORD length = _countof(buffer);
	if (!display.empty() && GetServiceKeyName(manager, display.c_str(), buffer, &length)) canonical = buffer;
	return 0;
}

static void wipe_string(tstring& value)
{
	if (!value.empty()) SecureZeroMemory(&value[0], value.size() * sizeof(TCHAR));
}

/* Zero a password on every return path. */
class PasswordGuard
{
public:
	explicit PasswordGuard(tstring& value) : value_(value) {}
	~PasswordGuard() { wipe_string(value_); }

private:
	tstring& value_;
	PasswordGuard(const PasswordGuard&);
	PasswordGuard& operator=(const PasswordGuard&);
};

/* ------------------------------------------------------------------ */
/* dump                                                               */
/* ------------------------------------------------------------------ */

static bool value_has_newline(const tstring& value)
{
	return value.find(_T('\r')) != tstring::npos || value.find(_T('\n')) != tstring::npos;
}

static void print_ini_value(const TCHAR* name, const tstring& value)
{
	_tprintf(_T("%s=%s\n"), name, value.c_str());
}

static void print_ini_quoted(const TCHAR* name, const tstring& value)
{
	bool quote = false;
	if (value.size())
	{
		if (_istspace((_TUCHAR)value[0]) || _istspace((_TUCHAR)value[value.size() - 1])) quote = true;
		if (value[0] == _T(';') || value[0] == _T('#') || value[0] == _T('[')) quote = true;
	}
	if (value.size() >= 2 && value[0] == _T('"') && value[value.size() - 1] == _T('"')) quote = true;

	if (quote) _tprintf(_T("%s=\"%s\"\n"), name, value.c_str());
	else _tprintf(_T("%s=%s\n"), name, value.c_str());
}

int config_dump(const TCHAR* service_name)
{
	ScHandleGuard manager(open_service_manager(SC_MANAGER_CONNECT));
	if (!manager)
	{
		print_message(stderr, NSSM_MESSAGE_OPEN_SERVICE_MANAGER_FAILED);
		return 2;
	}

	ScHandleGuard service(OpenService(manager, service_name, SERVICE_QUERY_CONFIG));
	if (!service)
	{
		_ftprintf(stderr, _T("nssm: cannot open service '%s': %s\n"), service_name, error_string(GetLastError()));
		return 3;
	}

	tstring canonical;
	canonical_service_name(manager, service_name, canonical);

	HKEY key = 0;
	if (open_config_key(canonical.c_str(), KEY_READ, &key, true))
	{
		_ftprintf(stderr, _T("nssm: service '%s' is not an NSSM service\n"), canonical.c_str());
		return 4;
	}
	RegistryKeyGuard key_guard(key);

	tstring application;
	bool present = false;
	settings_t* application_setting = find_setting(NSSM_REG_EXE);
	if (get_current(canonical, service, key, application_setting, 0, application, present) || !present)
	{
		_ftprintf(stderr, _T("%s: not an NSSM service\n"), canonical.c_str());
		return 5;
	}

	if (value_has_newline(application))
	{
		_ftprintf(stderr, _T("%s: %s contains a newline and cannot be represented in INI format\n"), canonical.c_str(), NSSM_REG_EXE);
		return 6;
	}

	_tprintf(_T("; NSSM configuration for %s\n"), canonical.c_str());
	print_ini_quoted(NSSM_NATIVE_NAME, canonical);
	print_ini_quoted(NSSM_REG_EXE, application);

	/* Scalar application parameters. */
	for (int i = 0; settings[i].name; i++)
	{
		const settings_t* setting = &settings[i];
		if (setting->native) continue;
		if (is_exit_setting(setting) || is_hook_setting(setting)) continue;
		if (is_dependency_setting(setting)) continue;
		if (is_env_setting(setting)) continue;
		if (str_equiv(setting->name, NSSM_REG_EXE)) continue;

		tstring value;
		bool has_value = false;
		if (get_current(canonical, service, key, setting, 0, value, has_value)) return 6;
		if (!has_value) continue;
		if (value_has_newline(value))
		{
			_ftprintf(stderr, _T("%s: %s contains a newline and cannot be represented in INI format\n"), canonical.c_str(), setting->name);
			return 7;
		}
		print_ini_quoted(setting->name, value);
	}

	/* Environment blocks. */
	for (int i = 0; settings[i].name; i++)
	{
		const settings_t* setting = &settings[i];
		if (!is_env_setting(setting)) continue;

		tstring block;
		bool has_value = false;
		if (get_current(canonical, service, key, setting, 0, block, has_value)) return 8;
		if (!has_value) continue;

		tstrings lines;
		split_lines(block, lines);
		for (size_t j = 0; j < lines.size(); j++)
		{
			if (value_has_newline(lines[j]))
			{
				_ftprintf(stderr, _T("%s: %s entry contains a newline\n"), canonical.c_str(), setting->name);
				return 9;
			}
			print_ini_quoted(setting->name, lines[j]);
		}
	}

	/* Dependencies. */
	{
		tstrings services;
		tstrings groups;
		if (get_dependencies(canonical, service, services, groups)) return 10;
		for (size_t i = 0; i < services.size(); i++) print_ini_quoted(NSSM_NATIVE_DEPENDONSERVICE, services[i]);
		for (size_t i = 0; i < groups.size(); i++) print_ini_quoted(NSSM_NATIVE_DEPENDONGROUP, groups[i]);
	}

	/* Exit actions. */
	{
		tstrings names;
		tstrings actions;
		if (enumerate_exit_actions(canonical.c_str(), names, actions)) return 11;
		for (size_t i = 0; i < names.size(); i++)
		{
			if (str_equiv(names[i].c_str(), NSSM_DEFAULT_STRING) && !_tcsicmp(actions[i].c_str(), exit_action_strings[NSSM_EXIT_RESTART])) continue;
			tstring name = tstring(NSSM_REG_EXIT) + _T(".") + names[i];
			print_ini_value(name.c_str(), actions[i]);
		}
	}

	/* Hooks. */
	{
		tstrings names;
		tstrings commands;
		if (enumerate_hooks(canonical.c_str(), names, commands)) return 12;
		for (size_t i = 0; i < names.size(); i++)
		{
			if (value_has_newline(commands[i]))
			{
				_ftprintf(stderr, _T("%s: hook %s contains a newline and cannot be represented in INI format\n"), canonical.c_str(), names[i].c_str());
				return 12;
			}
			tstring name = tstring(NSSM_REG_HOOK) + _T(".") + names[i];
			print_ini_quoted(name.c_str(), commands[i]);
		}
	}

	/* Native settings. */
	{
		QUERY_SERVICE_CONFIG* config = query_service_config(canonical.c_str(), service);
		if (!config) return 13;

		tstring displayname = config->lpDisplayName ? config->lpDisplayName : _T("");
		if (value_has_newline(displayname))
		{
			HeapFree(GetProcessHeap(), 0, config);
			_ftprintf(stderr, _T("%s: %s contains a newline and cannot be represented in INI format\n"), canonical.c_str(), NSSM_NATIVE_DISPLAYNAME);
			return 14;
		}
		if (displayname.size() && _tcsicmp(displayname.c_str(), canonical.c_str())) print_ini_quoted(NSSM_NATIVE_DISPLAYNAME, displayname);

		unsigned long startup = NSSM_STARTUP_AUTOMATIC;
		get_service_startup(canonical.c_str(), service, config, &startup);
		if (startup < NSSM_STARTUP_AUTOMATIC || startup > NSSM_STARTUP_DISABLED) startup = NSSM_STARTUP_AUTOMATIC;
		if (startup != NSSM_STARTUP_AUTOMATIC) print_ini_value(NSSM_NATIVE_STARTUP, startup_strings[startup]);

		const TCHAR* username = config->lpServiceStartName ? config->lpServiceStartName : _T("");
		const TCHAR* well_known = well_known_username(username);
		if (username[0] && (!well_known || !str_equiv(well_known, NSSM_LOCALSYSTEM_ACCOUNT))) print_ini_quoted(NSSM_NATIVE_OBJECTNAME, username);

		HeapFree(GetProcessHeap(), 0, config);

		tstring description;
		bool has_description = false;
		settings_t* description_setting = find_setting(NSSM_NATIVE_DESCRIPTION);
		if (get_current(canonical, service, key, description_setting, 0, description, has_description) == 0 && description.size())
		{
			if (value_has_newline(description))
			{
				_ftprintf(stderr, _T("%s: %s contains a newline and cannot be represented in INI format\n"), canonical.c_str(), NSSM_NATIVE_DESCRIPTION);
				return 14;
			}
			print_ini_quoted(NSSM_NATIVE_DESCRIPTION, description);
		}
	}

	return 0;
}

/* ------------------------------------------------------------------ */
/* diff / apply / install                                             */
/* ------------------------------------------------------------------ */

static int read_password_file(const TCHAR* path, tstring& password)
{
	HANDLE handle = CreateFile(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (handle == INVALID_HANDLE_VALUE)
	{
		_ftprintf(stderr, _T("nssm: cannot open password file: %s\n"), error_string(GetLastError()));
		return 1;
	}

	char buffer[4096];
	DWORD got = 0;
	if (!ReadFile(handle, buffer, sizeof(buffer) - 1, &got, NULL))
	{
		CloseHandle(handle);
		_ftprintf(stderr, _T("nssm: cannot read password file: %s\n"), error_string(GetLastError()));
		SecureZeroMemory(buffer, sizeof(buffer));
		return 2;
	}
	CloseHandle(handle);
	buffer[got] = '\0';

	/*
	  Use the same decoder as the INI parser: UTF-8 with or without BOM,
	  UTF-16LE/BE with BOM, or the ANSI code page.  Notepad on older Windows
	  saves "Unicode" as UTF-16LE, which a UTF-8-only reader would mangle.
	*/
	TCHAR* text = 0;
	TCHAR decode_error[512];
	if (ini_decode((const unsigned char*)buffer, got, &text, decode_error, _countof(decode_error)))
	{
		_ftprintf(stderr, _T("nssm: cannot decode password file: %s\n"), decode_error);
		SecureZeroMemory(buffer, sizeof(buffer));
		return 3;
	}

	size_t len = _tcslen(text);
	while (len && (text[len - 1] == _T('\r') || text[len - 1] == _T('\n'))) text[--len] = _T('\0');
	password.assign(text, len);
	SecureZeroMemory(text, (len + 1) * sizeof(TCHAR));
	HeapFree(GetProcessHeap(), 0, text);
	SecureZeroMemory(buffer, sizeof(buffer));
	return 0;
}

static int load_password(const TCHAR* path, tstring& password)
{
	if (path && path[0]) return read_password_file(path, password);

	TCHAR buffer[1024];
	DWORD len = GetEnvironmentVariable(_T("NSSM_PASSWORD"), buffer, _countof(buffer));
	if (len > 0 && len < _countof(buffer))
	{
		password = buffer;
		SecureZeroMemory(buffer, sizeof(buffer));
		return 0;
	}

	password.clear();
	SecureZeroMemory(buffer, sizeof(buffer));
	return 0;
}

static int prepare(const TCHAR* service_name, const TCHAR* path, tstring& canonical, ini_file_t& file, desired_list& desired)
{
	ini_file_init(&file);
	desired.clear();

	TCHAR error[1024];
	if (ini_load(path, &file, error, _countof(error)))
	{
		_ftprintf(stderr, _T("nssm: %s: %s\n"), path, error);
		return 1;
	}

	tstring file_name;
	if (load_desired(file, desired, file_name))
	{
		ini_file_free(&file);
		return 2;
	}

	if (service_name && service_name[0])
	{
		canonical = service_name;
		if (file_name.size() && _tcsicmp(file_name.c_str(), service_name))
		{
			_ftprintf(stderr, _T("nssm: %s: %s does not match service name '%s'\n"), file.path, NSSM_NATIVE_NAME, service_name);
			ini_file_free(&file);
			return 3;
		}
	}
	else
	{
		if (!file_name.size())
		{
			_ftprintf(stderr, _T("nssm: %s: %s is required when no service name is given\n"), file.path, NSSM_NATIVE_NAME);
			ini_file_free(&file);
			return 4;
		}
		canonical = file_name;
	}

	if (canonical.size() >= SERVICE_NAME_LENGTH)
	{
		_ftprintf(stderr, _T("nssm: service name is too long\n"));
		ini_file_free(&file);
		return 5;
	}

	ScHandleGuard manager(open_service_manager(SC_MANAGER_CONNECT));
	if (!manager)
	{
		print_message(stderr, NSSM_MESSAGE_OPEN_SERVICE_MANAGER_FAILED);
		ini_file_free(&file);
		return 6;
	}

	canonical_service_name(manager, canonical.c_str(), canonical);

	return 0;
}

int config_diff(const TCHAR* service_name, const TCHAR* path, const TCHAR* password_file)
{
	(void)password_file;

	tstring canonical;
	ini_file_t file;
	desired_list desired;

	int ret = prepare(service_name, path, canonical, file, desired);
	if (ret) return 2;

	ScHandleGuard manager(open_service_manager(SC_MANAGER_CONNECT));
	if (!manager)
	{
		ini_file_free(&file);
		return 2;
	}

	ScHandleGuard service(OpenService(manager, canonical.c_str(), SERVICE_QUERY_CONFIG));
	if (!service)
	{
		_ftprintf(stderr, _T("nssm: service '%s' does not exist\n"), canonical.c_str());
		ini_file_free(&file);
		return 2;
	}

	HKEY key = 0;
	if (open_config_key(canonical.c_str(), KEY_READ, &key, true))
	{
		_ftprintf(stderr, _T("nssm: service '%s' is not an NSSM service\n"), canonical.c_str());
		ini_file_free(&file);
		return 2;
	}
	RegistryKeyGuard key_guard(key);

	tstring application;
	bool present = false;
	if (get_current(canonical, service, key, find_setting(NSSM_REG_EXE), 0, application, present) || !present)
	{
		_ftprintf(stderr, _T("nssm: service '%s' is not an NSSM service\n"), canonical.c_str());
		ini_file_free(&file);
		return 2;
	}

	change_list changes;
	if (compute_changes(canonical, service, key, desired, changes))
	{
		_ftprintf(stderr, _T("nssm: cannot read the current configuration of '%s'\n"), canonical.c_str());
		ini_file_free(&file);
		return 2;
	}

	for (size_t i = 0; i < changes.size(); i++) print_change(changes[i]);
	if (!changes.size()) _tprintf(_T("No changes.\n"));

	ini_file_free(&file);
	return changes.size() ? 1 : 0;
}

int config_apply(const TCHAR* service_name, const TCHAR* path, const TCHAR* password_file)
{
	tstring canonical;
	tstring password;
	ini_file_t file;
	desired_list desired;

	int ret = prepare(service_name, path, canonical, file, desired);
	if (ret) return ret;
	if (load_password(password_file, password))
	{
		ini_file_free(&file);
		return 6;
	}
	PasswordGuard password_guard(password);

	ScHandleGuard manager(open_service_manager(SC_MANAGER_CONNECT));
	if (!manager)
	{
		ini_file_free(&file);
		return 7;
	}

	ScHandleGuard service(OpenService(manager, canonical.c_str(), SERVICE_QUERY_CONFIG | SERVICE_CHANGE_CONFIG | SERVICE_QUERY_STATUS));
	if (!service)
	{
		unsigned long error = GetLastError();
		if (error != ERROR_SERVICE_DOES_NOT_EXIST)
		{
			_ftprintf(stderr, _T("nssm: cannot open service '%s': %s\n"), canonical.c_str(), error_string(error));
			ini_file_free(&file);
			return 8;
		}

		const desired_t* account = find_desired(desired, NSSM_NATIVE_OBJECTNAME, 0);
		if (account && objectname_needs_password(canonical.c_str(), account->value) && password.empty())
		{
			_ftprintf(stderr, _T("nssm: %s requires a password for account '%s'; use --password-file or set NSSM_PASSWORD\n"), NSSM_NATIVE_OBJECTNAME, account->value.c_str());
			ini_file_free(&file);
			return 9;
		}

		nssm_service_t* fresh = alloc_nssm_service();
		if (!fresh)
		{
			ini_file_free(&file);
			return 9;
		}
		set_nssm_service_defaults(fresh);
		_sntprintf_s(fresh->name, _countof(fresh->name), _TRUNCATE, _T("%s"), canonical.c_str());

		const desired_t* application = find_desired(desired, NSSM_REG_EXE, 0);
		_sntprintf_s(fresh->exe, _countof(fresh->exe), _TRUNCATE, _T("%s"), application->value.c_str());

		int installed = install_service(fresh);
		cleanup_nssm_service(fresh);
		if (installed)
		{
			ini_file_free(&file);
			return 10;
		}
		service.reset(OpenService(manager, canonical.c_str(), SERVICE_QUERY_CONFIG | SERVICE_CHANGE_CONFIG | SERVICE_QUERY_STATUS));
		if (!service)
		{
			_ftprintf(stderr, _T("nssm: cannot open service '%s': %s\n"), canonical.c_str(), error_string(GetLastError()));
			ini_file_free(&file);
			return 11;
		}
	}

	/*
	  Check readability before opening with write access: KEY_WRITE includes
	  KEY_SET_VALUE, which makes the registry helper create the key.  We must
	  not leave an empty Parameters key behind on a non-NSSM service.
	*/
	HKEY read_key = 0;
	if (open_config_key(canonical.c_str(), KEY_READ, &read_key, true))
	{
		_ftprintf(stderr, _T("nssm: service '%s' is not an NSSM service\n"), canonical.c_str());
		ini_file_free(&file);
		return 12;
	}
	RegistryKeyGuard read_guard(read_key);

	tstring application;
	bool present = false;
	if (get_current(canonical, service, read_key, find_setting(NSSM_REG_EXE), 0, application, present) || !present)
	{
		_ftprintf(stderr, _T("nssm: service '%s' is not an NSSM service\n"), canonical.c_str());
		ini_file_free(&file);
		return 13;
	}
	read_guard.close();

	HKEY key = 0;
	if (open_config_key(canonical.c_str(), KEY_READ | KEY_WRITE, &key, true))
	{
		_ftprintf(stderr, _T("nssm: cannot open the parameters key for '%s'\n"), canonical.c_str());
		ini_file_free(&file);
		return 14;
	}
	RegistryKeyGuard key_guard(key);

	change_list changes;
	if (compute_changes(canonical, service, key, desired, changes))
	{
		_ftprintf(stderr, _T("nssm: cannot read the current configuration of '%s'\n"), canonical.c_str());
		ini_file_free(&file);
		return 15;
	}

	if (!changes.size())
	{
		_tprintf(_T("No changes.\n"));
		ini_file_free(&file);
		return 0;
	}

	for (size_t i = 0; i < changes.size(); i++)
	{
		if (!str_equiv(changes[i].setting->name, NSSM_NATIVE_OBJECTNAME)) continue;
		if (!changes[i].has_new) continue;
		if (objectname_needs_password(canonical.c_str(), changes[i].new_value) && password.empty())
		{
			_ftprintf(stderr, _T("nssm: %s requires a password for account '%s'; use --password-file or set NSSM_PASSWORD\n"), NSSM_NATIVE_OBJECTNAME, changes[i].new_value.c_str());
			ini_file_free(&file);
			return 16;
		}
	}

	int errors = apply_changes(canonical, service, key, changes, password);
	ini_file_free(&file);

	if (errors)
	{
		_ftprintf(stderr, _T("nssm: some settings could not be applied\n"));
		return 17;
	}

	_tprintf(_T("Applied %lu change(s).\n"), (unsigned long)changes.size());

	SERVICE_STATUS status;
	if (QueryServiceStatus(service, &status) && status.dwCurrentState != SERVICE_STOPPED)
	{
		_tprintf(_T("Restart the service to apply the new settings.\n"));
	}

	return 0;
}

int config_install(const TCHAR* service_name, const TCHAR* path, const TCHAR* password_file)
{
	tstring canonical;
	ini_file_t file;
	desired_list desired;

	int ret = prepare(service_name, path, canonical, file, desired);
	if (ret) return ret;
	ini_file_free(&file);

	ScHandleGuard manager(open_service_manager(SC_MANAGER_CONNECT));
	if (!manager)
	{
		print_message(stderr, NSSM_MESSAGE_OPEN_SERVICE_MANAGER_FAILED);
		return 7;
	}

	if (service_exists(manager, canonical.c_str()))
	{
		_ftprintf(stderr, _T("nssm: service '%s' already exists; use 'nssm apply' to update it\n"), canonical.c_str());
		return 8;
	}

	return config_apply(canonical.c_str(), path, password_file);
}
