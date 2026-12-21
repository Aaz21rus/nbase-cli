# E2E tests for nbase3 server + nbase-cli (Windows, PowerShell 5.1+).
#
# The suite creates a throw-away workspace: copies the server, vendor nbserver
# and nbclient.dll, a generated nbaseconfig.json, and a CLI copy with its own
# nbcliconfig.ini. CLI tokens are isolated by pointing LOCALAPPDATA at a temp
# profile. It never touches the real bin\users.json, dblist.json or session.dat.
#
# Usage:
#   powershell -NoProfile -ExecutionPolicy Bypass -File e2e-tests.ps1 `
#       -ServerExe path\nbase3.exe -CliExe path\nbase-cli.exe `
#       -NbserverExe path\nbserver.exe -NbclientDll path\nbclient.dll
param(
    [Parameter(Mandatory = $true)][string]$ServerExe,
    [Parameter(Mandatory = $true)][string]$CliExe,
    [Parameter(Mandatory = $true)][string]$NbserverExe,
    [Parameter(Mandatory = $true)][string]$NbclientDll,
    [switch]$KeepTemp,
    [switch]$VerboseOutput
)

$ErrorActionPreference = 'Stop'
$script:Pass = 0
$script:Failures = New-Object System.Collections.ArrayList
$script:VerboseOutput = [bool]$VerboseOutput

function Write-Step([string]$Message) {
    Write-Host ""
    Write-Host "=== $Message ===" -ForegroundColor Cyan
}

function Assert-True([bool]$Condition, [string]$Message) {
    if ($Condition) {
        $script:Pass++
        Write-Host "  OK: $Message"
    }
    else {
        [void]$script:Failures.Add($Message)
        Write-Host "  FAIL: $Message" -ForegroundColor Red
    }
}

function Assert-Equal($Actual, $Expected, [string]$Message) {
    $a = if ($null -eq $Actual) { '<null>' } else { [string]$Actual }
    $e = if ($null -eq $Expected) { '<null>' } else { [string]$Expected }
    Assert-True ($a -eq $e) ("$Message (expected '$e', got '$a')")
}

function Assert-NoError($Response, [string]$Message) {
    $err = $null
    if ($null -ne $Response -and $null -ne $Response.PSObject.Properties['err']) {
        $err = [int]$Response.err
    }
    Assert-True ($null -eq $err -or $err -eq 0) ("$Message (err=$err msg=$($Response.msg))")
}

function Quote-Arg([string]$Value) {
    if ($null -eq $Value) { return '""' }
    if ($Value.Length -eq 0) { return '""' }
    if ($Value -notmatch '[\s"]') { return $Value }
    $s = $Value -replace '(\\*)"', '$1$1\"'
    $s = $s -replace '(\\+)$', '$1$1'
    return '"' + $s + '"'
}

function Invoke-Cli {
    param(
        [string[]]$Arguments,
        [string]$InputText = $null,
        [int]$TimeoutSec = 90,
        [string]$WorkDir = $null
    )
    if ($null -eq $WorkDir) { $WorkDir = $script:WorkDir }
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $script:CliExeCopy
    $psi.Arguments = (($Arguments | ForEach-Object { Quote-Arg $_ }) -join ' ')
    $psi.WorkingDirectory = $WorkDir
    $psi.UseShellExecute = $false
    $psi.CreateNoWindow = $true
    $psi.RedirectStandardInput = $true
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.EnvironmentVariables['LOCALAPPDATA'] = $script:ProfileDir
    $psi.EnvironmentVariables['PATH'] = $script:TempBin + ';' + $env:PATH
    $p = [System.Diagnostics.Process]::Start($psi)
    $outTask = $p.StandardOutput.ReadToEndAsync()
    $errTask = $p.StandardError.ReadToEndAsync()
    if ($null -ne $InputText) { $p.StandardInput.Write($InputText) }
    $p.StandardInput.Close()
    if (-not $p.WaitForExit($TimeoutSec * 1000)) {
        try { $p.Kill() } catch {}
        throw "CLI timeout ($TimeoutSec s): $($Arguments -join ' ')"
    }
    $p.WaitForExit()
    $result = [pscustomobject]@{
        ExitCode = $p.ExitCode
        StdOut   = $outTask.Result
        StdErr   = $errTask.Result
        Args     = $Arguments
    }
    if ($script:VerboseOutput) {
        Write-Host ("    CLI: " + ($Arguments -join ' ')) -ForegroundColor DarkGray
        if ($result.StdOut) { Write-Host ("    OUT: " + $result.StdOut.Trim()) -ForegroundColor DarkGray }
        if ($result.StdErr) { Write-Host ("    ERR: " + $result.StdErr.Trim()) -ForegroundColor DarkGray }
    }
    return $result
}

function ConvertTo-JsonObject([string]$Text) {
    if ([string]::IsNullOrWhiteSpace($Text)) { return $null }
    try { return $Text | ConvertFrom-Json } catch { return $null }
}

function Invoke-Http {
    param(
        [string]$Method = 'GET',
        [string]$Path,
        [string]$Body = $null,
        [string]$Token = $null,
        [int]$TimeoutSec = 60
    )
    $uri = $script:BaseUrl + $Path
    $req = [System.Net.HttpWebRequest]::Create($uri)
    $req.Method = $Method
    $req.Timeout = $TimeoutSec * 1000
    $req.ReadWriteTimeout = $TimeoutSec * 1000
    $req.Proxy = $null
    if ($Token) {
        $req.Headers.Add('Authorization', "Bearer $Token")
    }
    if (-not [string]::IsNullOrEmpty($Body)) {
        $bytes = [System.Text.Encoding]::UTF8.GetBytes($Body)
        $req.ContentType = 'application/json'
        $req.ContentLength = $bytes.Length
        $stream = $req.GetRequestStream()
        $stream.Write($bytes, 0, $bytes.Length)
        $stream.Close()
    }
    try {
        $resp = $req.GetResponse()
    }
    catch [System.Net.WebException] {
        $resp = $_.Exception.Response
        if ($null -eq $resp) { throw }
    }
    $status = [int]$resp.StatusCode
    $reader = New-Object System.IO.StreamReader($resp.GetResponseStream(), [System.Text.Encoding]::UTF8)
    $text = $reader.ReadToEnd()
    $reader.Close()
    $resp.Close()
    $obj = ConvertTo-JsonObject $text
    $result = [pscustomobject]@{ Status = $status; Text = $text; Json = $obj }
    if ($script:VerboseOutput) {
        Write-Host ("    HTTP: $Method $Path -> $status") -ForegroundColor DarkGray
        if ($text) { Write-Host ("    BODY: " + $text.Trim()) -ForegroundColor DarkGray }
    }
    return $result
}

function Get-FreePort {
    $listener = New-Object System.Net.Sockets.TcpListener([System.Net.IPAddress]::Loopback, 0)
    $listener.Start()
    $port = $listener.LocalEndpoint.Port
    $listener.Stop()
    return $port
}

function Wait-ServerHealth([int]$TimeoutSec = 45) {
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    $lastError = $null
    while ((Get-Date) -lt $deadline) {
        if ($script:ServerProcess.HasExited) {
            throw "Server exited during startup (exit code $($script:ServerProcess.ExitCode))"
        }
        try {
            $r = Invoke-Http -Method 'GET' -Path '/auth/health' -TimeoutSec 3
            if ($r.Status -eq 200) { return $r }
            $lastError = "HTTP status $($r.Status)"
        }
        catch {
            $lastError = $_.Exception.Message
        }
        Start-Sleep -Milliseconds 250
    }
    throw "Server did not become ready within $TimeoutSec seconds (last error: $lastError)"
}

function Start-TestServer {
    $script:ServerOut = Join-Path $script:TempRoot 'server.out'
    $script:ServerErr = Join-Path $script:TempRoot 'server.err'
    $script:ServerProcess = Start-Process -FilePath (Join-Path $script:TempBin 'nbase3.exe') `
        -WorkingDirectory $script:TempBin -PassThru `
        -RedirectStandardOutput $script:ServerOut -RedirectStandardError $script:ServerErr
}

function Stop-TestServer {
    if ($null -ne $script:ServerProcess) {
        try {
            if (-not $script:ServerProcess.HasExited) {
                Stop-Process -Id $script:ServerProcess.Id -Force -ErrorAction SilentlyContinue
                $script:ServerProcess.WaitForExit(5000) | Out-Null
            }
        } catch {}
    }
    # Kill only nbserver processes whose command line points into this test root.
    # Compare by the unique temp-dir basename: nbserver may report paths with
    # forward slashes even though $TempRoot uses backslashes.
    $tempName = Split-Path $script:TempRoot -Leaf
    try {
        Get-CimInstance Win32_Process -Filter "Name='nbserver.exe'" -ErrorAction SilentlyContinue |
            Where-Object { $_.CommandLine -like "*$tempName*" } |
            ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
    } catch {}
    Start-Sleep -Milliseconds 200
}

function Show-ServerLogs {
    if ($null -ne $script:ServerOut -and (Test-Path $script:ServerOut)) {
        Write-Host "--- server stdout ---" -ForegroundColor Yellow
        Get-Content $script:ServerOut -ErrorAction SilentlyContinue | Select-Object -Last 30 | ForEach-Object { Write-Host $_ }
    }
    if ($null -ne $script:ServerErr -and (Test-Path $script:ServerErr)) {
        Write-Host "--- server stderr ---" -ForegroundColor Yellow
        Get-Content $script:ServerErr -ErrorAction SilentlyContinue | Select-Object -Last 30 | ForEach-Object { Write-Host $_ }
    }
}

# ---------------------------------------------------------------------------
# Workspace
# ---------------------------------------------------------------------------
$script:TempRoot = Join-Path $env:TEMP ('nbase-e2e-' + [guid]::NewGuid().ToString('N'))
$script:TempBin = Join-Path $script:TempRoot 'bin'
$script:TempData = Join-Path $script:TempRoot 'data'
$script:CliBin = Join-Path $script:TempRoot 'cli\bin'
$script:ProfileDir = Join-Path $script:TempRoot 'profile'
$script:WorkDir = Join-Path $script:TempRoot 'work'
$script:CliExeCopy = Join-Path $script:CliBin 'nbase-cli.exe'
$script:ServerPort = Get-FreePort
$script:BaseUrl = "http://127.0.0.1:$($script:ServerPort)"
$script:OldPath = $env:PATH
$script:OldLocalAppData = $env:LOCALAPPDATA
$script:Password = 'TestPass123!'
$script:ServerProcess = $null
$script:ServerOut = $null
$script:ServerErr = $null

try {
    foreach ($d in @($script:TempBin, $script:TempData, $script:CliBin, $script:ProfileDir, $script:WorkDir,
                     (Join-Path $script:TempBin 'logs'), (Join-Path $script:TempBin 'public'))) {
        New-Item -ItemType Directory -Force -Path $d | Out-Null
    }

    Copy-Item -LiteralPath $ServerExe -Destination (Join-Path $script:TempBin 'nbase3.exe') -Force
    Copy-Item -LiteralPath $NbserverExe -Destination (Join-Path $script:TempBin 'nbserver.exe') -Force
    Copy-Item -LiteralPath $NbclientDll -Destination (Join-Path $script:TempBin 'nbclient.dll') -Force
    Copy-Item -LiteralPath $CliExe -Destination $script:CliExeCopy -Force

    $config = [ordered]@{
        listeners = @(
            [ordered]@{ address = '127.0.0.1'; port = $script:ServerPort; use_ssl = $false }
        )
        app = [ordered]@{
            document_root = './public'
            threads_num = 4
            enable_pre_routing_handler = $true
            upload = [ordered]@{ client_max_body_size = '100M'; client_max_memory_body_size = '64K' }
            cors = [ordered]@{
                enable = $true
                allow_origins = @('http://localhost:5173', 'http://127.0.0.1:5173')
                allow_methods = @('GET', 'POST', 'PUT', 'DELETE', 'OPTIONS')
                allow_headers = @('Content-Type', 'Authorization')
                allow_credentials = $false
                max_age = 86400
            }
        }
        auth = [ordered]@{
            users_file = 'users.json'
            audit_file = 'logs/auth.log'
            session_ttl_minutes = 30
            idle_timeout_minutes = 30
            absolute_timeout_minutes = 30
            max_sessions_per_user = 5
            max_login_attempts = 5
            login_window_seconds = 60
            lockout_minutes = 15
            password_min_length = 10
            pbkdf2_iterations = 1000
            allow_setup = $true
        }
        app_name = 'nbase'
        app_version = 'e2e-test'
        startup_tmpdb = $false
    }
    [System.IO.File]::WriteAllText(
        (Join-Path $script:TempBin 'nbaseconfig.json'),
        ($config | ConvertTo-Json -Depth 10),
        (New-Object System.Text.UTF8Encoding($false)))

    $cliConfig = "server = $($script:BaseUrl)`r`n"
    [System.IO.File]::WriteAllText((Join-Path $script:CliBin 'nbcliconfig.ini'), $cliConfig, (New-Object System.Text.UTF8Encoding($false)))

    $env:LOCALAPPDATA = $script:ProfileDir
    $env:PATH = $script:TempBin + ';' + $env:PATH

    Write-Step "Start isolated server on $($script:ServerPort)"
    Start-TestServer
    $health = Wait-ServerHealth
    Assert-True ($health.Status -eq 200) 'GET /auth/health returns 200'
    Assert-True ($null -ne $health.Json) 'health body is JSON'
    Assert-Equal ([int]$health.Json.err) 0 'health err=0'
    Assert-True ($health.Json.configured -eq $false) 'health initially configured=false'
    Assert-True ($health.Json.setup_allowed -eq $true) 'health initially setup_allowed=true'

    Write-Step "CLI setup / auth"
    $r = Invoke-Cli -Arguments @('--setup', '--user', 'admin', '--password-stdin') -InputText "$($script:Password)`n"
    Assert-Equal $r.ExitCode 0 'CLI setup exit code 0'
    Assert-True ($r.StdOut -match 'Administrator created') 'CLI setup reports created admin'

    $r = Invoke-Cli -Arguments @('--whoami')
    Assert-Equal $r.ExitCode 0 'CLI whoami exit code 0'
    Assert-True ($r.StdOut -match 'admin') 'CLI whoami prints admin'

    $r = Invoke-Cli -Arguments @('-V', '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 0 'CLI -V exit code 0'
    Assert-True ($r.StdOut -match 'nbase server') 'CLI -V prints server version'
    Assert-True ($r.StdOut -match 'nbserver:') 'CLI -V prints nbserver version'

    Write-Step "CLI auth commands"
    $r = Invoke-Cli -Arguments @('--setup', '--user', 'admin', '--password-stdin') -InputText "$($script:Password)`n"
    Assert-Equal $r.ExitCode 1 'CLI duplicate setup fails'
    Assert-True ($r.StdOut -match 'Setup failed') 'CLI duplicate setup reports failure'

    $r = Invoke-Cli -Arguments @('--logout')
    Assert-Equal $r.ExitCode 0 'CLI logout exit code 0'
    Assert-True ($r.StdOut -match 'Logged out') 'CLI logout reports success'
    $r = Invoke-Cli -Arguments @('--whoami')
    Assert-Equal $r.ExitCode 1 'CLI whoami after logout fails'
    Assert-True ($r.StdOut -match 'Not logged in') 'CLI whoami after logout says not logged in'

    $r = Invoke-Cli -Arguments @('--login', '--user', 'admin', '--password-stdin') -InputText "WrongPass123!`n"
    Assert-Equal $r.ExitCode 1 'CLI login with wrong password fails'
    Assert-True ($r.StdOut -match 'Login failed') 'CLI login with wrong password reports failure'

    $r = Invoke-Cli -Arguments @('--login', '--user', 'admin', '--password-stdin') -InputText "$($script:Password)`n"
    Assert-Equal $r.ExitCode 0 'CLI login exit code 0'
    Assert-True ($r.StdOut -match 'Logged in as admin') 'CLI login reports success'
    $r = Invoke-Cli -Arguments @('--whoami', '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 0 'CLI whoami with --server after command exit code 0'
    $r = Invoke-Cli -Arguments @('--server', $script:BaseUrl, '--whoami')
    Assert-Equal $r.ExitCode 0 'CLI whoami with --server before command exit code 0'

    Write-Step "CLI help / version / errors"
    $r = Invoke-Cli -Arguments @('--help')
    Assert-Equal $r.ExitCode 0 'CLI --help exit code 0'
    Assert-True ($r.StdOut -match '--server') 'CLI --help lists --server'
    Assert-True ($r.StdOut -match 'AUTH COMMANDS') 'CLI --help lists auth commands'
    Assert-True ($r.StdOut -match '--open') 'CLI --help lists --open command'
    Assert-True ($r.StdOut -match '--user') 'CLI --help documents --user'
    Assert-True ($r.StdOut -notmatch '-c <command>') 'CLI --help no longer mentions -c command option'
    $r = Invoke-Cli -Arguments @('-h')
    Assert-Equal $r.ExitCode 0 'CLI -h exit code 0'

    $r = Invoke-Cli -Arguments @('version')
    Assert-Equal $r.ExitCode 1 'bare version command is rejected'
    $r = Invoke-Cli -Arguments @('--version')
    Assert-Equal $r.ExitCode 0 'CLI --version exit code 0'

    $r = Invoke-Cli -Arguments @('-q', 'select 1')
    Assert-Equal $r.ExitCode 1 'CLI -q (lowercase) is rejected'
    $r = Invoke-Cli -Arguments @('--run')
    Assert-Equal $r.ExitCode 1 'CLI --run is rejected (server mode removed)'
    $r = Invoke-Cli -Arguments @('-r')
    Assert-Equal $r.ExitCode 1 'CLI -r is rejected'
    $r = Invoke-Cli -Arguments @('-p')
    Assert-Equal $r.ExitCode 1 'CLI -p without value is rejected'
    $r = Invoke-Cli -Arguments @('no-such-command')
    Assert-Equal $r.ExitCode 1 'CLI unknown command is rejected'
    $r = Invoke-Cli -Arguments @('--open=clidb', '-p', '3020')
    Assert-Equal $r.ExitCode 1 'CLI rejects command flag with =value'
    $r = Invoke-Cli -Arguments @('--login', '--user')
    Assert-Equal $r.ExitCode 1 'CLI rejects --user without a value'

    $cliCfgPath = Join-Path $script:CliBin 'nbcliconfig.ini'
    $validCliConfig = [System.IO.File]::ReadAllText($cliCfgPath)
    [System.IO.File]::WriteAllText($cliCfgPath, "server = ftp://127.0.0.1:1`r`n", (New-Object System.Text.UTF8Encoding($false)))
    $r = Invoke-Cli -Arguments @('-V')
    Assert-Equal $r.ExitCode 1 'CLI rejects invalid server in config'
    Assert-True ($r.StdOut -match 'Invalid server address') 'CLI invalid config reports address error'
    $r = Invoke-Cli -Arguments @('-V', '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 0 'CLI --server overrides invalid config'
    [System.IO.File]::WriteAllText($cliCfgPath, $validCliConfig, (New-Object System.Text.UTF8Encoding($false)))
    $r = Invoke-Cli -Arguments @('--server')
    Assert-Equal $r.ExitCode 1 'CLI --server without value is rejected'
    $r = Invoke-Cli -Arguments @('-V', '--server', 'ftp://example')
    Assert-Equal $r.ExitCode 1 'CLI rejects invalid --server value'

    Write-Step "CLI DB lifecycle and SQL"
    $dbPort = Get-FreePort
    $r = Invoke-Cli -Arguments @('--create', 'clidb', '-p', "$dbPort", '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 0 'CLI create exit code 0'
    $createJson = ConvertTo-JsonObject $r.StdOut
    Assert-NoError $createJson 'CLI create response has no error'
    Assert-True (Test-Path (Join-Path $script:TempData 'clidb')) 'relative DB path created under server data dir'

    $r = Invoke-Cli -Arguments @('-p', "$dbPort", '-Q', 'select 1', '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 0 'CLI -Q select 1 exit code 0'
    Assert-True ($r.StdOut -match 'results') 'CLI -Q response contains results'
    if ($script:VerboseOutput) { Write-Host $r.StdOut }

    $r = Invoke-Cli -Arguments @('-p', "$dbPort", '-Q', 'CREATE TABLE e2e_test (id int primary key, txt nvarchar(50))', '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 0 'CLI -Q CREATE TABLE exit code 0'

    $r = Invoke-Cli -Arguments @('-p', "$dbPort", '-Q', "INSERT INTO e2e_test (id, txt) VALUES (1, 'hello')", '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 0 'CLI -Q INSERT 1 exit code 0'

    $r = Invoke-Cli -Arguments @('-p', "$dbPort", '-Q', 'SELECT txt FROM e2e_test WHERE id = 1', '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 0 'CLI -Q SELECT exit code 0'
    Assert-True ($r.StdOut -match 'hello') 'CLI -Q SELECT returns hello'
    if ($script:VerboseOutput) { Write-Host $r.StdOut }

    $r = Invoke-Cli -Arguments @('--backup', '-p', "$dbPort", '--backuppath', 'e2e_backup', '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 0 'CLI backup exit code 0'
    Assert-True (Test-Path (Join-Path $script:TempData 'e2e_backup')) 'relative backup path created under server data dir'
    $backupJson = ConvertTo-JsonObject $r.StdOut
    Assert-NoError $backupJson 'CLI backup response has no error'

    $r = Invoke-Cli -Arguments @('-p', "$dbPort", '-Q', "INSERT INTO e2e_test (id, txt) VALUES (2, 'world')", '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 0 'CLI -Q INSERT 2 exit code 0'

    $r = Invoke-Cli -Arguments @('--restore', 'clidb', '-p', "$dbPort", '-b', 'e2e_backup', '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 0 'CLI restore exit code 0'

    $r = Invoke-Cli -Arguments @('-p', "$dbPort", '-Q', 'SELECT txt FROM e2e_test WHERE id = 2', '--server', $script:BaseUrl)
    Assert-True ($r.StdOut -notmatch 'world') 'restore removed row inserted after backup'
    $r = Invoke-Cli -Arguments @('-p', "$dbPort", '-Q', 'SELECT txt FROM e2e_test WHERE id = 1', '--server', $script:BaseUrl)
    Assert-True ($r.StdOut -match 'hello') 'restored database still contains row 1'

    $r = Invoke-Cli -Arguments @('-p', "$dbPort", '-v', 'e2e_id=1', '-Q', 'SELECT txt FROM e2e_test WHERE id = $(e2e_id)', '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 0 'CLI -v variable substitution exit code 0'
    Assert-True ($r.StdOut -match 'hello') 'CLI -v substitutes variable in SQL'

    $r = Invoke-Cli -Arguments @('-p', "$dbPort", '-e', '-f', 'text', '-Q', 'select 1', '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 0 'CLI -e echo exit code 0'
    Assert-True ($r.StdOut -match 'select 1') 'CLI -e echoes SQL statement'
    Assert-True ($r.StdOut -match 'Query 1') 'CLI -e still prints query result'

    $r = Invoke-Cli -Arguments @('-p', "$dbPort", '-f', 'readable', '-Q', 'select 1', '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 0 'CLI -f readable exit code 0'
    Assert-True ($r.StdOut -match 'results') 'CLI -f readable prints JSON result'

    $r = Invoke-Cli -Arguments @('--port', "$dbPort", '--query', 'SELECT txt FROM e2e_test WHERE id = $(e2e_id)', '--variable', 'e2e_id=1', '--format', 'json', '--echo', '--redirect', '1', '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 0 'CLI long options (--port/--query/--variable/--format/--echo/--redirect) exit code 0'
    Assert-True ($r.StdOut -match 'hello') 'CLI long options return data'
    Assert-True ($r.StdErr -match 'SELECT txt') 'CLI --echo --redirect 1 writes echo to stderr'

    $longFile = Join-Path $script:WorkDir 'longinput.sql'
    $longOut = Join-Path $script:WorkDir 'longoutput.txt'
    [System.IO.File]::WriteAllText($longFile, "select 1`r`n", (New-Object System.Text.UTF8Encoding($false)))
    $r = Invoke-Cli -Arguments @('--port', "$dbPort", '--input', $longFile, '--format', 'text', '--output', $longOut, '--redirect', '1', '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 0 'CLI long options (--input/--format/--output/--redirect) exit code 0'
    Assert-True ((Test-Path $longOut) -and ((Get-Content $longOut -Raw) -match 'Query')) 'CLI --output writes query result to file'

    $r = Invoke-Cli -Arguments @('-p', "$dbPort", '-Q', 'select * from e2e_missing_table', '-R', '1', '--server', $script:BaseUrl)
    Assert-True ($r.ExitCode -ne 0) 'CLI SQL error exit code non-zero'
    Assert-True ($r.StdErr -match 'ERROR') 'CLI -R 1 sends error message to stderr'

    $sqlFile1 = Join-Path $script:WorkDir 'script1.sql'
    $sqlFile2 = Join-Path $script:WorkDir 'script2.sql'
    [System.IO.File]::WriteAllText($sqlFile1, ":setvar e2e_id 1`r`nSELECT txt FROM e2e_test WHERE id = `$(e2e_id)`r`nGO`r`n", (New-Object System.Text.UTF8Encoding($false)))
    [System.IO.File]::WriteAllText($sqlFile2, "SELECT txt FROM e2e_test WHERE id = 1`r`nGO`r`n", (New-Object System.Text.UTF8Encoding($false)))
    $r = Invoke-Cli -Arguments @('-i', $sqlFile1, '-i', $sqlFile2, '-p', "$dbPort", '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 0 'CLI -i with two files and directives exit code 0'
    Assert-True ($r.StdOut -match 'hello') 'CLI -i executes SQL with :setvar directive'

    $r = Invoke-Cli -Arguments @('--backup', '-p', "$dbPort", '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 1 'CLI backup without -b fails'
    $r = Invoke-Cli -Arguments @('--restore', 'clidb', '-p', "$dbPort", '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 1 'CLI restore without -b fails'

    $r = Invoke-Cli -Arguments @('--dblist', '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 0 'CLI --dblist exit code 0'
    Assert-True ($r.StdOut -match "$dbPort") 'CLI --dblist lists running database port'
    $r = Invoke-Cli -Arguments @('--version', '-p', "$dbPort", '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 0 'CLI version -p exit code 0'
    Assert-True ($r.StdOut -match "server on port $dbPort") 'CLI version -p prints database version'

    $r = Invoke-Cli -Arguments @('-p', "$dbPort", '-Q', 'select 1', '--', '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 1 'CLI -- makes following --server a literal argument (rejected)'

    $r = Invoke-Cli -Arguments @('--stop', '-p', "$dbPort", '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 0 'CLI stop exit code 0'
    $r = Invoke-Cli -Arguments @('-c', 'OPEN', 'clidb', '-p', "$dbPort", '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 1 'CLI -c option is removed'
    $r = Invoke-Cli -Arguments @('--command', 'OPEN', 'clidb', '--port', "$dbPort", '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 1 'CLI --command option is removed'
    $r = Invoke-Cli -Arguments @('create', 'legacy', '-p', "$dbPort", '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 1 'CLI bare command is rejected'
    $r = Invoke-Cli -Arguments @('--whoami', '--logout')
    Assert-Equal $r.ExitCode 1 'CLI rejects two command flags'
    $r = Invoke-Cli -Arguments @('--port', "$dbPort", '--open', 'clidb', '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 0 'CLI --open before options and command order'
    $r = Invoke-Cli -Arguments @('-p', "$dbPort", '-Q', 'SELECT txt FROM e2e_test WHERE id = 1', '--server', $script:BaseUrl)
    Assert-True ($r.StdOut -match 'hello') 'DB reopened via --open still has data'
    $r = Invoke-Cli -Arguments @('--close', '-p', "$dbPort", '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 0 'CLI --close alias for stop exit code 0'
    $r = Invoke-Cli -Arguments @('--open', 'clidb', '-p', "$dbPort", '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 0 'CLI reopen after --close exit code 0'
    $r = Invoke-Cli -Arguments @('--delete', 'clidb', '-p', "$dbPort", '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 0 'CLI delete exit code 0'

    $absDbPath = Join-Path $script:TempData 'clidb_abs'
    $absPort = Get-FreePort
    $r = Invoke-Cli -Arguments @('--create', $absDbPath, '-p', "$absPort", '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 0 'CLI create with absolute DB path exit code 0'
    Assert-True (Test-Path $absDbPath) 'absolute DB path created as given'
    $r = Invoke-Cli -Arguments @('--delete', $absDbPath, '-p', "$absPort", '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 0 'CLI delete absolute path DB exit code 0'

    Write-Step "Direct HTTP API"
    $h = Invoke-Http -Path '/auth/health' -Method 'GET'
    Assert-True ($h.Json.configured -eq $true) 'health configured=true after setup'
    $badHealthPort = Invoke-Http -Path '/auth/health?port=39999' -Method 'GET'
    Assert-True ($badHealthPort.Status -eq 200) 'health with unavailable port still HTTP 200'
    Assert-True ($badHealthPort.Json.database.available -eq $false) 'health unavailable port has available=false'
    $noauthLogout = Invoke-Http -Method 'POST' -Path '/auth/logout' -Body '{}'
    Assert-Equal $noauthLogout.Status 401 'POST /auth/logout without token -> HTTP 401'
    $noauth = Invoke-Http -Method 'POST' -Path '/jsonapi' -Body '{"cmd":65}'
    Assert-Equal $noauth.Status 401 'POST /jsonapi without token -> HTTP 401'

    $loginBody = @{ login = 'admin'; password = 'TestPass123!' } | ConvertTo-Json -Compress
    $login = Invoke-Http -Method 'POST' -Path '/auth/login' -Body $loginBody
    Assert-Equal ([int]$login.Json.err) 0 'HTTP /auth/login success'
    $apiToken = $login.Json.token
    Assert-True (-not [string]::IsNullOrEmpty($apiToken)) 'HTTP login returns token'

    $me = Invoke-Http -Method 'GET' -Path '/auth/me' -Token $apiToken
    Assert-Equal ([int]$me.Json.err) 0 'GET /auth/me success'
    Assert-True ($me.Json.user.login -eq 'admin') 'GET /auth/me returns admin'
    $mePost = Invoke-Http -Method 'POST' -Path '/auth/me' -Body '{}' -Token $apiToken
    Assert-Equal ([int]$mePost.Json.err) 0 'POST /auth/me success'

    $httpDbPort = Get-FreePort
    $createBody = @{ cmd = 34; port = $httpDbPort; dbpath = 'httpdb' } | ConvertTo-Json -Compress
    $cr = Invoke-Http -Method 'POST' -Path '/jsonapi' -Body $createBody -Token $apiToken
    Assert-True ($cr.Status -eq 200) 'POST /jsonapi create HTTP 200'
    Assert-NoError $cr.Json 'POST /jsonapi create has no error'

    $sqlBody = @{ port = $httpDbPort; sql = 'select 1' } | ConvertTo-Json -Compress
    $sq = Invoke-Http -Method 'POST' -Path '/sqlquery' -Body $sqlBody -Token $apiToken
    Assert-True ($sq.Status -eq 200) 'POST /sqlquery HTTP 200'
    Assert-True ($sq.Text -match 'results') 'POST /sqlquery contains results'

    $healthPort = Invoke-Http -Path "/auth/health?port=$httpDbPort" -Method 'GET'
    Assert-True ($healthPort.Json.database.available -eq $true) 'health ?port reports running database'
    Assert-True (-not [string]::IsNullOrEmpty($healthPort.Json.database.version)) 'health ?port returns db version'
    Assert-True ($healthPort.Json.nbserver.ok -eq $true) 'health reports local nbserver ok'
    Assert-True ($healthPort.Json.nbserver.build -match '^\d+\.') 'health reports nbserver build'

    $unauthSqlQuery = Invoke-Http -Method 'POST' -Path '/sqlquery' -Body $sqlBody
    Assert-Equal $unauthSqlQuery.Status 401 'POST /sqlquery without token -> HTTP 401'
    $unauthSqlApi = Invoke-Http -Method 'POST' -Path '/sqlapi' -Body '{"cmd":96,"port":1,"sql":"select 1"}'
    Assert-Equal $unauthSqlApi.Status 401 'POST /sqlapi without token -> HTTP 401'
    $unauthData = Invoke-Http -Method 'GET' -Path '/apidata/result0_0?recordstartindex=0&recordendindex=1'
    Assert-Equal $unauthData.Status 401 'GET /apidata without token -> HTTP 401'
    $unauthMe = Invoke-Http -Method 'GET' -Path '/auth/me'
    Assert-Equal $unauthMe.Status 401 'GET /auth/me without token -> HTTP 401'

    $listResp = Invoke-Http -Method 'POST' -Path '/jsonapi' -Body '{"cmd":65}' -Token $apiToken
    Assert-NoError $listResp.Json 'POST /jsonapi GETDBLIST has no error'
    Assert-True ($listResp.Text -match "$httpDbPort") 'GETDBLIST contains httpdb port'
    $unknownCmd = Invoke-Http -Method 'POST' -Path '/jsonapi' -Body '{"cmd":999}' -Token $apiToken
    Assert-True ($null -ne $unknownCmd.Json -and [int]$unknownCmd.Json.err -ne 0) 'POST /jsonapi unknown command returns error'

    $createTable = @{ port = $httpDbPort; sql = 'CREATE TABLE e2e_http (id int primary key, txt nvarchar(50))' } | ConvertTo-Json -Compress
    $r = Invoke-Http -Method 'POST' -Path '/sqlquery' -Body $createTable -Token $apiToken
    Assert-True ($r.Status -eq 200) 'POST /sqlquery CREATE TABLE HTTP 200'
    $insert = @{ port = $httpDbPort; sql = "INSERT INTO e2e_http (id, txt) VALUES (1, 'http_hello')" } | ConvertTo-Json -Compress
    $r = Invoke-Http -Method 'POST' -Path '/sqlquery' -Body $insert -Token $apiToken
    Assert-True ($r.Status -eq 200) 'POST /sqlquery INSERT HTTP 200'

    Write-Step "HTTP /sqlapi and /apidata"
    $schemaBody = @{ cmd = 64; port = $httpDbPort } | ConvertTo-Json -Compress
    $schema = Invoke-Http -Method 'POST' -Path '/sqlapi' -Body $schemaBody -Token $apiToken
    Assert-True ($schema.Status -eq 200) 'POST /sqlapi GETDBSCHEMA HTTP 200'
    Assert-True ($schema.Text.Length -gt 0) 'GETDBSCHEMA returns non-empty schema'

    $connBody = '{"cmd":66}'
    $conn = Invoke-Http -Method 'POST' -Path '/jsonapi' -Body $connBody -Token $apiToken
    Assert-NoError $conn.Json 'POST /jsonapi GETCONNECT has no error'
    $idconnect = [int]$conn.Json.idconnect
    Assert-True ($idconnect -ge 0) 'GETCONNECT returned idconnect'

    $sqlApiBody = @{ cmd = 96; idconnect = $idconnect; queryNumber = 1; port = $httpDbPort; sql = 'SELECT txt FROM e2e_http WHERE id = 1' } | ConvertTo-Json -Compress
    $sqlApi = Invoke-Http -Method 'POST' -Path '/sqlapi' -Body $sqlApiBody -Token $apiToken
    Assert-True ($sqlApi.Status -eq 200) 'POST /sqlapi HTTP 200'
    Assert-True ($sqlApi.Text -match 'queryNumber') 'POST /sqlapi returns query metadata'
    if ($script:VerboseOutput) { Write-Host $sqlApi.Text }

    $data = Invoke-Http -Method 'GET' -Path "/apidata/result$($idconnect)_0?recordstartindex=0&recordendindex=10" -Token $apiToken
    Assert-True ($data.Status -eq 200) 'GET /apidata HTTP 200'
    Assert-True ($data.Text -match 'http_hello') 'GET /apidata returns inserted row value'
    if ($script:VerboseOutput) { Write-Host $data.Text }

    $sqlResBody = @{ cmd = 97; idconnect = $idconnect; queryNumber = 1; port = $httpDbPort } | ConvertTo-Json -Compress
    $sqlRes = Invoke-Http -Method 'POST' -Path '/sqlapi' -Body $sqlResBody -Token $apiToken
    Assert-True ($sqlRes.Status -eq 200) 'POST /sqlapi SQL_RES HTTP 200'
    Assert-True ($sqlRes.Text -match 'queryNumber') 'POST /sqlapi SQL_RES returns query metadata'

    $sqlStopBody = @{ cmd = 98; idconnect = $idconnect; queryNumber = 1; port = $httpDbPort } | ConvertTo-Json -Compress
    $sqlStop = Invoke-Http -Method 'POST' -Path '/sqlapi' -Body $sqlStopBody -Token $apiToken
    Assert-True ($sqlStop.Status -eq 200) 'POST /sqlapi SQL_STOP_QUERY HTTP 200'

    $closeBody = @{ cmd = 67; nums = @($idconnect) } | ConvertTo-Json -Compress
    $close = Invoke-Http -Method 'POST' -Path '/jsonapi' -Body $closeBody -Token $apiToken
    Assert-NoError $close.Json 'POST /jsonapi CLOSECONNECTION has no error'

    Write-Step "HTTP /jsonapi DB lifecycle"
    $backupBody = @{ cmd = 36; port = $httpDbPort; backuppath = 'http_backup' } | ConvertTo-Json -Compress
    $backupResp = Invoke-Http -Method 'POST' -Path '/jsonapi' -Body $backupBody -Token $apiToken
    Assert-NoError $backupResp.Json 'POST /jsonapi BACKUP has no error'
    Assert-True (Test-Path (Join-Path $script:TempData 'http_backup')) 'HTTP BACKUP created file under server data dir'

    $insert2 = @{ port = $httpDbPort; sql = "INSERT INTO e2e_http (id, txt) VALUES (2, 'http_after_backup')" } | ConvertTo-Json -Compress
    $r = Invoke-Http -Method 'POST' -Path '/sqlquery' -Body $insert2 -Token $apiToken
    Assert-True ($r.Status -eq 200) 'POST /sqlquery INSERT 2 HTTP 200'

    $restoreBody = @{ cmd = 37; port = $httpDbPort; dbpath = 'httpdb'; backuppath = 'http_backup' } | ConvertTo-Json -Compress
    $restoreResp = Invoke-Http -Method 'POST' -Path '/jsonapi' -Body $restoreBody -Token $apiToken
    Assert-NoError $restoreResp.Json 'POST /jsonapi RESTORE has no error'
    $afterRestore = @{ port = $httpDbPort; sql = 'SELECT txt FROM e2e_http WHERE id = 2' } | ConvertTo-Json -Compress
    $r = Invoke-Http -Method 'POST' -Path '/sqlquery' -Body $afterRestore -Token $apiToken
    Assert-True ($r.Text -notmatch 'http_after_backup') 'RESTORE removed row inserted after backup'
    $afterRestore1 = @{ port = $httpDbPort; sql = 'SELECT txt FROM e2e_http WHERE id = 1' } | ConvertTo-Json -Compress
    $r = Invoke-Http -Method 'POST' -Path '/sqlquery' -Body $afterRestore1 -Token $apiToken
    Assert-True ($r.Text -match 'http_hello') 'RESTORE kept original row'

    $stopBody = @{ cmd = 35; port = $httpDbPort } | ConvertTo-Json -Compress
    $stopResp = Invoke-Http -Method 'POST' -Path '/jsonapi' -Body $stopBody -Token $apiToken
    Assert-NoError $stopResp.Json 'POST /jsonapi STOP has no error'
    $openBody = @{ cmd = 32; port = $httpDbPort; dbpath = 'httpdb' } | ConvertTo-Json -Compress
    $openResp = Invoke-Http -Method 'POST' -Path '/jsonapi' -Body $openBody -Token $apiToken
    Assert-NoError $openResp.Json 'POST /jsonapi OPEN has no error'
    $afterOpen = @{ port = $httpDbPort; sql = 'SELECT txt FROM e2e_http WHERE id = 1' } | ConvertTo-Json -Compress
    $r = Invoke-Http -Method 'POST' -Path '/sqlquery' -Body $afterOpen -Token $apiToken
    Assert-True ($r.Text -match 'http_hello') 'DB opened via HTTP still has data'

    $deleteBody = @{ cmd = 38; port = $httpDbPort; dbpath = 'httpdb'; stop = 1 } | ConvertTo-Json -Compress
    $deleteResp = Invoke-Http -Method 'POST' -Path '/jsonapi' -Body $deleteBody -Token $apiToken
    Assert-NoError $deleteResp.Json 'POST /jsonapi DELETE has no error'
    $listAfterDelete = Invoke-Http -Method 'POST' -Path '/jsonapi' -Body '{"cmd":65}' -Token $apiToken
    Assert-True ($listAfterDelete.Text -notmatch "$httpDbPort") 'GETDBLIST no longer contains deleted httpdb port'

    Write-Step "CLI output flags"
    $shellPort = Get-FreePort
    $r = Invoke-Cli -Arguments @('--create', 'shelldb', '-p', "$shellPort", '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 0 'CLI create shelldb exit code 0'
    $r = Invoke-Cli -Arguments @('-p', "$shellPort", '-Q', 'CREATE TABLE e2e_test (id int primary key, txt nvarchar(50))', '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 0 'CLI create shell table exit code 0'
    $r = Invoke-Cli -Arguments @('-p', "$shellPort", '-Q', "INSERT INTO e2e_test (id, txt) VALUES (1, 'shell-hello')", '--server', $script:BaseUrl)
    Assert-Equal $r.ExitCode 0 'CLI insert shell row exit code 0'

    $outFile = Join-Path $script:WorkDir 'query.out'
    $r = Invoke-Cli -Arguments @('-p', "$shellPort", '-Q', 'select 1', '-o', $outFile, '-R', '1', '--server', $script:BaseUrl)
    Assert-True (Test-Path $outFile) 'CLI -o wrote output file'

    $r = Invoke-Cli -Arguments @('-p', "$shellPort", '-Q', 'select 1', '-f', 'text', '--server', $script:BaseUrl)
    Assert-True ($r.StdOut -match 'Query') 'CLI -f text prints text format'

    $r = Invoke-Cli -Arguments @('-p', "$shellPort", '--server', $script:BaseUrl) -InputText ":info`nexit`n"
    Assert-True ($r.StdOut -match "Connected to database on port $shellPort") 'shell -p starts connected to port'
    Assert-True ($r.StdOut -match 'shelldb') 'shell :info sees shelldb'

    $shellInput = @'
:dblist
:port {SHELL_PORT}
:info
:version
:createdb shelldb2 -p {SHELL_PORT2}
:port {SHELL_PORT}
:setvar e2e_id 1
:listvar
SELECT txt FROM e2e_test WHERE id = $(e2e_id)
:list
GO
:reset
:list
:r {SQLFILE}
:list
GO
:backupdb -p {SHELL_PORT} -b shell_backup
INSERT INTO e2e_test (id, txt) VALUES (2, 'shell-world')
GO
:restoredb shelldb -p {SHELL_PORT} -b shell_backup
SELECT txt FROM e2e_test WHERE id = 2
GO
SELECT txt FROM e2e_test WHERE id = 1
GO
:stopdb -p {SHELL_PORT}
:opendb shelldb -p {SHELL_PORT}
SELECT txt FROM e2e_test WHERE id = 1
GO
:deletedb shelldb2 -p {SHELL_PORT2}
:help
:deletedb shelldb -p {SHELL_PORT}
exit
'@
    $shellPort2 = Get-FreePort
    $rFile = Join-Path $script:WorkDir 'readfile.sql'
    [System.IO.File]::WriteAllText($rFile, "SELECT 'file-marker'`r`n", (New-Object System.Text.UTF8Encoding($false)))
    $shellInput = $shellInput.Replace('{SHELL_PORT2}', "$shellPort2").Replace('{SHELL_PORT}', "$shellPort").Replace('{SQLFILE}', $rFile)
    $r = Invoke-Cli -Arguments @('--server', $script:BaseUrl) -InputText $shellInput
    Assert-Equal $r.ExitCode 0 'comprehensive shell session exit code 0'
    Assert-True ($r.StdOut -match 'Switched to database') 'shell :port / :createdb switch database'
    Assert-True ($r.StdOut -match 'shelldb') 'shell :info contains database name'
    Assert-True ($r.StdOut -match 'e2e_id') 'shell :listvar lists variable'
    Assert-True ($r.StdOut -match 'shell-hello') 'shell SQL with :setvar returns data'
    Assert-True ($r.StdOut -match 'file-marker') 'shell :r executes file from buffer'
    Assert-True ($r.StdOut -notmatch 'shell-world') 'shell :restoredb removed row inserted after backup'
    Assert-True ($r.StdOut -match 'buffer is empty') 'shell :reset cleared the buffer'
    Assert-True (Test-Path (Join-Path $script:TempData 'shell_backup')) 'shell :backupdb created file under server data dir'
    Assert-True ($r.StdOut -match ':dblist') 'shell :help works inside session'
    Assert-True ($r.StdOut -match 'nbase server') 'shell :version prints server version'

    $shellLoginInput = ":login`nadmin`n$($script:Password)`nexit`n"
    $r = Invoke-Cli -Arguments @('--logout')
    Assert-Equal $r.ExitCode 0 'CLI logout before :login test'
    $r = Invoke-Cli -Arguments @('--login') -InputText "admin`n$($script:Password)`n"
    Assert-Equal $r.ExitCode 0 'CLI interactive login exit code 0'
    Assert-True ($r.StdOut -match 'Logged in as admin') 'CLI interactive login reports success'
    $r = Invoke-Cli -Arguments @('--logout')
    Assert-Equal $r.ExitCode 0 'CLI logout before shell :login test'
    $r = Invoke-Cli -Arguments @('--server', $script:BaseUrl) -InputText $shellLoginInput
    Assert-Equal $r.ExitCode 0 'shell :login session exit code 0'
    $r = Invoke-Cli -Arguments @('--whoami')
    Assert-Equal $r.ExitCode 0 'CLI whoami works after shell :login'

    $shellQuitInput = "quit`n"
    $r = Invoke-Cli -Arguments @('--server', $script:BaseUrl) -InputText $shellQuitInput
    Assert-Equal $r.ExitCode 0 'shell quit exits with code 0'

    $aliasInput = ":h`n:l`n:lv`n:read $rFile`n:list`n:?`n:exit`n"
    $r = Invoke-Cli -Arguments @('--server', $script:BaseUrl) -InputText $aliasInput
    Assert-Equal $r.ExitCode 0 'shell aliases :h/:l/:lv/:read/:?/:exit exit code 0'
    Assert-True ($r.StdOut -match 'Shell directives') 'shell :h / :? print help'
    Assert-True ($r.StdOut -match 'buffer is empty') 'shell :l lists empty buffer'
    Assert-True ($r.StdOut -match 'no variables set') 'shell :lv lists variables'
    Assert-True ($r.StdOut -match 'file-marker') 'shell :read alias loads file'
    $r = Invoke-Cli -Arguments @('--server', $script:BaseUrl) -InputText ":quit`n"
    Assert-Equal $r.ExitCode 0 'shell :quit alias exits with code 0'

    Write-Step "Auth HTTP routes"
    $meAfter = Invoke-Http -Method 'GET' -Path '/auth/me' -Token $apiToken
    Assert-Equal ([int]$meAfter.Json.err) 0 'token still valid before logout'
    $logout = Invoke-Http -Method 'POST' -Path '/auth/logout' -Token $apiToken -Body '{}'
    Assert-NoError $logout.Json 'POST /auth/logout has no error'
    $meAfterLogout = Invoke-Http -Method 'GET' -Path '/auth/me' -Token $apiToken
    Assert-Equal $meAfterLogout.Status 401 'token invalid after logout'

    $setupAgainBody = @{ login = 'admin'; password = $script:Password } | ConvertTo-Json -Compress
    $setupAgain = Invoke-Http -Method 'POST' -Path '/auth/setup' -Body $setupAgainBody
    Assert-Equal ([int]$setupAgain.Json.err) 409 'POST /auth/setup after configured -> err 409'

    $badLoginBody = @{ login = 'admin'; password = 'WrongPassword123!' } | ConvertTo-Json -Compress
    $badLogin = Invoke-Http -Method 'POST' -Path '/auth/login' -Body $badLoginBody
    Assert-True ($null -ne $badLogin.Json -and [int]$badLogin.Json.err -ne 0) 'POST /auth/login wrong password returns error'
    $noTokenMe = Invoke-Http -Method 'GET' -Path '/auth/me'
    Assert-Equal $noTokenMe.Status 401 'GET /auth/me without token -> HTTP 401'

    $pwLoginBody = @{ login = 'admin'; password = $script:Password } | ConvertTo-Json -Compress
    $pwLogin = Invoke-Http -Method 'POST' -Path '/auth/login' -Body $pwLoginBody
    Assert-Equal ([int]$pwLogin.Json.err) 0 'HTTP login before password change succeeds'
    $pwToken = $pwLogin.Json.token
    $newPassword = 'NewTestPass456!'
    $changeBody = @{ old_password = $script:Password; new_password = $newPassword } | ConvertTo-Json -Compress
    $change = Invoke-Http -Method 'POST' -Path '/auth/password' -Body $changeBody -Token $pwToken
    Assert-NoError $change.Json 'POST /auth/password has no error'
    $meAfterChange = Invoke-Http -Method 'GET' -Path '/auth/me' -Token $pwToken
    Assert-Equal $meAfterChange.Status 401 'password change revokes existing sessions'
    $oldLogin = Invoke-Http -Method 'POST' -Path '/auth/login' -Body $pwLoginBody
    Assert-True ([int]$oldLogin.Json.err -ne 0) 'HTTP login with old password fails after change'
    $newLoginBody = @{ login = 'admin'; password = $newPassword } | ConvertTo-Json -Compress
    $newLogin = Invoke-Http -Method 'POST' -Path '/auth/login' -Body $newLoginBody
    Assert-Equal ([int]$newLogin.Json.err) 0 'HTTP login with new password succeeds'

    $r = Invoke-Cli -Arguments @('--whoami')
    Assert-Equal $r.ExitCode 1 'CLI token invalid after password change'
    $r = Invoke-Cli -Arguments @('--login', '--user', 'admin', '--password-stdin') -InputText "$newPassword`n"
    Assert-Equal $r.ExitCode 0 'CLI login with new password succeeds'
    $r = Invoke-Cli -Arguments @('--whoami')
    Assert-Equal $r.ExitCode 0 'CLI whoami succeeds after re-login'
}
catch {
    Write-Host ""
    Write-Host ("TEST ERROR: " + $_.Exception.Message) -ForegroundColor Red
    if ($script:VerboseOutput) { Write-Host $_.ScriptStackTrace }
    [void]$script:Failures.Add("Unhandled error: $($_.Exception.Message)")
    Show-ServerLogs
}
finally {
    Stop-TestServer
    $env:PATH = $script:OldPath
    $env:LOCALAPPDATA = $script:OldLocalAppData
    if (-not $KeepTemp) {
        for ($i = 0; $i -lt 5; $i++) {
            try {
                Remove-Item -LiteralPath $script:TempRoot -Recurse -Force -ErrorAction Stop
                break
            }
            catch {
                Start-Sleep -Milliseconds 300
            }
        }
    }
    else {
        Write-Host "Kept test workspace: $($script:TempRoot)"
    }
}

Write-Host ""
Write-Host ("E2E result: {0} passed, {1} failed" -f $script:Pass, $script:Failures.Count)
if ($script:Failures.Count -gt 0) {
    Write-Host "Failed checks:" -ForegroundColor Red
    foreach ($f in $script:Failures) { Write-Host ("  - " + $f) -ForegroundColor Red }
    exit 1
}
exit 0
