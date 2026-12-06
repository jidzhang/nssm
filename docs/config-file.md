# Declarative configuration (INI front-end)

This is an **additive** front-end. It does not replace or change the existing
registry model:

- The service runtime still reads only
  `HKLM\SYSTEM\CurrentControlSet\Services\<name>\Parameters`.
- No configuration file is needed at service start.
- `install`, `edit`, `get`, `set`, `reset`, `dump`, `list`, `remove`, the GUI
  and the registry layout are unchanged.
- `apply` writes the same values `nssm set` writes, so the two styles can be
  mixed on the same service.

An INI file is compiled into the existing parameter model by
`nssm apply`. Think of it as version-controlled input for `nssm set`, not as a
second runtime.

## Commands

```bat
:: Export an existing service
nssm dump <service> --ini > service.ini

:: Show what would change; exit 0 = clean, 1 = drift, 2 = error
nssm diff <service> --config service.ini

:: Idempotent apply; creates the service when it does not exist
nssm apply <service> --config service.ini

:: Explicit install (the service must not exist)
nssm install --config service.ini
nssm install <service> --config service.ini
```

`install --config` takes the service name from `Name=` in the file. If a
service name is also given on the command line, it must match `Name=`.

`apply` and `install --config` require administrator rights. `diff` only
reads, but reading `Parameters` may still require an elevated prompt.

For a service account that requires a password (`ObjectName=`), pass
`--password-file <file>` or set the `NSSM_PASSWORD` environment variable.
The file may be UTF-8 (with or without BOM), UTF-16LE/BE with BOM, or the
ANSI code page, with an optional trailing newline. The password is never
written to the INI file or to NSSM's `Parameters` key; it is handed to the
SCM, which stores it as a service credential. If the desired account is
already the current account, the password is not needed and the account is
left untouched.

`apply` and `install --config` run with administrator rights. Treat the INI
file and any password file as privileged input: keep them in an
administrator-writable location and do not let unprivileged users modify
them.

## Format

Flat `Key=Value` pairs. Keys are the same names used by `nssm set`
(case-insensitive). Repeated keys are allowed for multi-value settings.

```ini
; service.ini
Name=MyService

Application=C:\app\svc.exe
AppParameters=--port 8080
AppDirectory=C:\app

DisplayName=My Service
Description=Background worker
Start=SERVICE_DELAYED_AUTO_START
ObjectName=NT AUTHORITY\LocalService

AppEnvironmentExtra=JAVA_HOME=C:\jdk
AppEnvironmentExtra=PATH=%PATH%;C:\app\bin

AppStdout=C:\logs\svc.out.log
AppStderr=C:\logs\svc.err.log
AppRotateFiles=1
AppRotateBytes=10485760

AppExit.Default=Restart
AppExit.1=Exit

AppEvents.Start/Pre=C:\app\pre-start.cmd
AppEvents.Exit/Post=C:\app\post-exit.cmd

DependOnService=Tcpip
DependOnGroup=NetworkProvider
```

Encoding: UTF-8 (with or without BOM), UTF-16LE or UTF-16BE (the UTF-16 forms
need a BOM). `nssm dump --ini` writes UTF-8, so `> service.ini` round-trips.

Comments: lines whose first non-space character is `;` or `#`.

Quoting: a value may be wrapped in double quotes to preserve leading or
trailing spaces. There are no escape sequences; Windows paths are used as-is.

Subparameters use a dot:

- `AppExit.Default`, `AppExit.<code>`
- `AppEvents.<Event>/<Action>` (`Start/Pre`, `Exit/Post`, ...)

Relative paths in `Application`, `AppDirectory`, `AppStdin`, `AppStdout` and
`AppStderr` are resolved against the directory containing the INI file.
`%VAR%` references are preserved for the service to expand at start time.

## Semantics

`apply` is declarative, not incremental:

- Every NSSM `App*` setting is owned by the file. A setting absent from the
  file is reset to its built-in default.
- `AppExit` and `AppEvents` entries absent from the file are removed, so stale
  per-exit-code actions and hooks do not linger.
- `DependOnService` and `DependOnGroup` are a complete snapshot. Omitting both
  removes all dependencies.
- Native settings (`DisplayName`, `Description`, `Start`, `ObjectName`,
  `Environment`) are only changed when they appear in the file. This avoids
  destroying values managed by AD/GPO or another tool. `dump --ini` emits them
  when they differ from the default, so a dump/apply round-trip is lossless.
- `Name` is metadata used by `install --config`; it is never applied to an
  existing service, and NSSM does not support renaming.

`diff` uses the same comparison logic and prints:

```
+ Key=value              value would be added
- Key=value              value would be removed
~ Key: old -> new        value would change
~ Key                    list change; lines below are +/-
```

## Compatibility notes

- `dump` without `--ini` produces exactly the same `nssm set` script as
  before.
- Legacy `install <service> <application> [args...]` is untouched. The
  `--config` form is only selected when `--config` is either the first
  argument or immediately follows the service name; anything else takes the
  legacy path.
- `apply` refuses to operate on a service that has no NSSM `Application`
  value.
- If `apply` fails halfway through, already-applied settings remain. Run
  `nssm diff` to see the remaining drift and `nssm apply` again.
- Values containing CR/LF cannot be represented in the INI format. `dump
  --ini` reports an error instead of writing a broken file. Use the classic
  `dump`/`set` interface for such values.
