#ifndef CONFIG_FILE_H
#define CONFIG_FILE_H

/*
  Declarative configuration front-end.

  An INI file is compiled down to the existing registry-backed parameter
  model.  The service runtime is unchanged; it still reads only
  HKLM\SYSTEM\CurrentControlSet\Services\<name>\Parameters.
*/

#include <windows.h>
#include <tchar.h>

/*
  Dumps the service configuration in INI format to stdout.
  Returns 0 on success.
*/
int config_dump(const TCHAR* service_name);

/*
  Compares the service with path.  Returns:
    0  no changes needed
    1  changes needed
    2  error
*/
int config_diff(const TCHAR* service_name, const TCHAR* path, const TCHAR* password);

/*
  Applies path to the service, creating the service if it does not exist.
  Returns 0 on success.
*/
int config_apply(const TCHAR* service_name, const TCHAR* path, const TCHAR* password);

/*
  Installs a new service from path.  The service name comes from the Name=
  entry unless service_name is non-NULL, in which case it is used and a Name=
  entry, if present, must match.
  Returns 0 on success.
*/
int config_install(const TCHAR* service_name, const TCHAR* path, const TCHAR* password);

#endif
