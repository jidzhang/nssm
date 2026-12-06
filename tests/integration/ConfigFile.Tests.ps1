<#
    ConfigFile.Tests.ps1 - Declarative INI front-end.

    Covers dump --ini, diff, apply and install --config against a real service.
    Requires Administrator (SCM operations).
#>

$here = $PSScriptRoot

Describe "Declarative configuration (INI)" {
    BeforeAll {
        . (Join-Path $here "Common.ps1")

        $script:nssmPath = Get-NssmPath
        $script:ServiceName = New-TestServiceName
        $script:AppPath = Get-TestProcessPath
        $script:AppArgs = Get-TestLongRunArgs
        $script:TempDir = Join-Path ([System.IO.Path]::GetTempPath()) ("nssm_cfg_" + [Guid]::NewGuid().ToString("N").Substring(0, 8))
        New-Item -ItemType Directory -Path $script:TempDir -Force | Out-Null

        $script:ConfigPath = Join-Path $script:TempDir "service.ini"
        $script:LogPath = Join-Path $script:TempDir "out.log"

        $script:Config = @(
            "Name=$($script:ServiceName)"
            "Application=$($script:AppPath)"
            "AppParameters=$($script:AppArgs)"
            "AppDirectory=$($script:TempDir)"
            "AppRestartDelay=4321"
            "AppStdout=$($script:LogPath)"
            "AppEnvironmentExtra=FOO=bar"
            "AppExit.Default=Ignore"
            "DependOnService=Tcpip"
        )
        Set-Content -LiteralPath $script:ConfigPath -Value $script:Config -Encoding UTF8

        $result = Invoke-NssmCommand -NssmPath $script:nssmPath -Arguments "install", "--config", $script:ConfigPath
        if ($result.ExitCode -ne 0) {
            throw "install --config failed: $($result.Stderr)"
        }
    }

    AfterAll {
        Uninstall-TestService -Name $script:ServiceName -NssmPath $script:nssmPath
        if (Test-Path -LiteralPath $script:TempDir) {
            Remove-Item -LiteralPath $script:TempDir -Recurse -Force -ErrorAction SilentlyContinue
        }
    }

    It "creates the service" {
        Test-ServiceExists -Name $script:ServiceName | Should Be $true
    }

    It "applies a numeric setting" {
        $r = Invoke-NssmCommand -NssmPath $script:nssmPath -Arguments "get", $script:ServiceName, "AppRestartDelay"
        $r.ExitCode | Should Be 0
        $r.Stdout.Trim() | Should Be "4321"
    }

    It "applies an environment block" {
        $r = Invoke-NssmCommand -NssmPath $script:nssmPath -Arguments "get", $script:ServiceName, "AppEnvironmentExtra"
        $r.ExitCode | Should Be 0
        $r.Stdout | Should Match "FOO=bar"
    }

    It "applies an exit action" {
        $r = Invoke-NssmCommand -NssmPath $script:nssmPath -Arguments "get", $script:ServiceName, "AppExit", "Default"
        $r.ExitCode | Should Be 0
        $r.Stdout.Trim() | Should Be "Ignore"
    }

    It "applies a dependency" {
        $r = Invoke-NssmCommand -NssmPath $script:nssmPath -Arguments "get", $script:ServiceName, "DependOnService"
        $r.ExitCode | Should Be 0
        $r.Stdout | Should Match "Tcpip"
    }

    It "reports no drift for the source file" {
        $r = Invoke-NssmCommand -NssmPath $script:nssmPath -Arguments "diff", $script:ServiceName, "--config", $script:ConfigPath
        $r.ExitCode | Should Be 0
        $r.Stdout | Should Match "No changes"
    }

    It "round-trips dump --ini" {
        $r = Invoke-NssmCommand -NssmPath $script:nssmPath -Arguments "dump", $script:ServiceName, "--ini"
        $r.ExitCode | Should Be 0
        $r.Stdout | Should Match "Application="

        $dumpPath = Join-Path $script:TempDir "dump.ini"
        Set-Content -LiteralPath $dumpPath -Value $r.Stdout -Encoding UTF8

        $d = Invoke-NssmCommand -NssmPath $script:nssmPath -Arguments "diff", $script:ServiceName, "--config", $dumpPath
        $d.ExitCode | Should Be 0
        $d.Stdout | Should Match "No changes"
    }

    It "treats well-known account aliases as equivalent" {
        $aliasPath = Join-Path $script:TempDir "account.ini"
        $aliasConfig = @(
            "Name=$($script:ServiceName)"
            "Application=$($script:AppPath)"
            "AppParameters=$($script:AppArgs)"
            "AppDirectory=$($script:TempDir)"
            "ObjectName=NT AUTHORITY\LocalService"
            "AppExit.Default=Exit"
        )
        Set-Content -LiteralPath $aliasPath -Value $aliasConfig -Encoding UTF8

        $r = Invoke-NssmCommand -NssmPath $script:nssmPath -Arguments "apply", $script:ServiceName, "--config", $aliasPath
        $r.ExitCode | Should Be 0

        $d = Invoke-NssmCommand -NssmPath $script:nssmPath -Arguments "dump", $script:ServiceName, "--ini"
        $d.ExitCode | Should Be 0
        $d.Stdout | Should Match "ObjectName=NT AUTHORITY\\LocalService"

        # The short spelling is the same account; it must not look like drift.
        $short = $d.Stdout -replace 'ObjectName=.*', 'ObjectName=LocalService'
        Set-Content -LiteralPath $aliasPath -Value $short -Encoding UTF8

        $r = Invoke-NssmCommand -NssmPath $script:nssmPath -Arguments "diff", $script:ServiceName, "--config", $aliasPath
        $r.ExitCode | Should Be 0
    }

    It "applies drift and removes values missing from the file" {
        $script:Config = @(
            "Name=$($script:ServiceName)"
            "Application=$($script:AppPath)"
            "AppParameters=$($script:AppArgs)"
            "AppDirectory=$($script:TempDir)"
            "AppRestartDelay=8765"
            "AppExit.Default=Exit"
        )
        Set-Content -LiteralPath $script:ConfigPath -Value $script:Config -Encoding UTF8

        $r = Invoke-NssmCommand -NssmPath $script:nssmPath -Arguments "apply", $script:ServiceName, "--config", $script:ConfigPath
        $r.ExitCode | Should Be 0

        $g = Invoke-NssmCommand -NssmPath $script:nssmPath -Arguments "get", $script:ServiceName, "AppRestartDelay"
        $g.Stdout.Trim() | Should Be "8765"

        $g = Invoke-NssmCommand -NssmPath $script:nssmPath -Arguments "get", $script:ServiceName, "AppStdout"
        $g.Stdout | Should BeNullOrEmpty

        $g = Invoke-NssmCommand -NssmPath $script:nssmPath -Arguments "get", $script:ServiceName, "AppEnvironmentExtra"
        $g.Stdout | Should BeNullOrEmpty

        $g = Invoke-NssmCommand -NssmPath $script:nssmPath -Arguments "get", $script:ServiceName, "DependOnService"
        $g.Stdout | Should BeNullOrEmpty
    }

    It "detects drift" {
        $driftPath = Join-Path $script:TempDir "drift.ini"
        $drift = @(
            "Name=$($script:ServiceName)"
            "Application=$($script:AppPath)"
            "AppParameters=$($script:AppArgs)"
            "AppDirectory=$($script:TempDir)"
            "AppRestartDelay=1111"
            "AppExit.Default=Exit"
        )
        Set-Content -LiteralPath $driftPath -Value $drift -Encoding UTF8

        $r = Invoke-NssmCommand -NssmPath $script:nssmPath -Arguments "diff", $script:ServiceName, "--config", $driftPath
        $r.ExitCode | Should Be 1
        $r.Stdout | Should Match "AppRestartDelay"
    }

    It "rejects unknown parameters" {
        $badPath = Join-Path $script:TempDir "bad.ini"
        Set-Content -LiteralPath $badPath -Encoding UTF8 -Value @(
            "Application=$($script:AppPath)"
            "NotASetting=1"
        )

        $r = Invoke-NssmCommand -NssmPath $script:nssmPath -Arguments "diff", $script:ServiceName, "--config", $badPath
        $r.ExitCode | Should Be 2
        $r.Stderr | Should Match "unknown parameter"
    }

    It "does not reset native settings that are absent from the file" {
        $set = Invoke-NssmCommand -NssmPath $script:nssmPath -Arguments "set", $script:ServiceName, "DisplayName", "NSSM Config Test"
        $set.ExitCode | Should Be 0

        $r = Invoke-NssmCommand -NssmPath $script:nssmPath -Arguments "apply", $script:ServiceName, "--config", $script:ConfigPath
        $r.ExitCode | Should Be 0

        $g = Invoke-NssmCommand -NssmPath $script:nssmPath -Arguments "get", $script:ServiceName, "DisplayName"
        $g.Stdout.Trim() | Should Be "NSSM Config Test"
    }

    It "removes stale exit actions and hooks" {
        $withEvents = @(
            "Name=$($script:ServiceName)"
            "Application=$($script:AppPath)"
            "AppParameters=$($script:AppArgs)"
            "AppDirectory=$($script:TempDir)"
            "AppExit.Default=Exit"
            "AppExit.1=Exit"
            "AppEvents.Start/Pre=$($script:AppPath) $($script:AppArgs)"
        )
        Set-Content -LiteralPath $script:ConfigPath -Value $withEvents -Encoding UTF8

        $r = Invoke-NssmCommand -NssmPath $script:nssmPath -Arguments "apply", $script:ServiceName, "--config", $script:ConfigPath
        $r.ExitCode | Should Be 0

        $d = Invoke-NssmCommand -NssmPath $script:nssmPath -Arguments "dump", $script:ServiceName, "--ini"
        $d.Stdout | Should Match "AppExit\.1=Exit"
        $d.Stdout | Should Match "AppEvents\.Start/Pre="

        # Now drop the per-code action and the hook.
        $withoutEvents = @(
            "Name=$($script:ServiceName)"
            "Application=$($script:AppPath)"
            "AppParameters=$($script:AppArgs)"
            "AppDirectory=$($script:TempDir)"
            "AppExit.Default=Exit"
        )
        Set-Content -LiteralPath $script:ConfigPath -Value $withoutEvents -Encoding UTF8

        $r = Invoke-NssmCommand -NssmPath $script:nssmPath -Arguments "apply", $script:ServiceName, "--config", $script:ConfigPath
        $r.ExitCode | Should Be 0

        $d = Invoke-NssmCommand -NssmPath $script:nssmPath -Arguments "dump", $script:ServiceName, "--ini"
        $d.Stdout | Should Not Match "AppExit\.1="
        $d.Stdout | Should Not Match "AppEvents\."
    }

    It "resolves relative paths against the INI directory" {
        $relative = @(
            "Name=$($script:ServiceName)"
            "Application=$($script:AppPath)"
            "AppParameters=$($script:AppArgs)"
            "AppDirectory=$($script:TempDir)"
            "AppStdout=.\relative.log"
        )
        Set-Content -LiteralPath $script:ConfigPath -Value $relative -Encoding UTF8

        $r = Invoke-NssmCommand -NssmPath $script:nssmPath -Arguments "apply", $script:ServiceName, "--config", $script:ConfigPath
        $r.ExitCode | Should Be 0

        $g = Invoke-NssmCommand -NssmPath $script:nssmPath -Arguments "get", $script:ServiceName, "AppStdout"
        $g.Stdout.Trim() | Should Be (Join-Path $script:TempDir "relative.log")
    }
}
