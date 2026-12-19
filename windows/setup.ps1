# Private MSYS2 with the toolkit's build tools. Changes nothing outside its folder: no
# PATH entry, no registry, no service. To remove it, delete the folder.
# It can be run again at any time: it repairs, and updates the tools.
param([string]$Folder = (Join-Path $env:LOCALAPPDATA 'eufyctl\msys64'))
$ErrorActionPreference = 'Stop'
$Url = 'https://github.com/msys2/msys2-installer/releases/download/2026-11-20/msys2-base-x86_64-20261120.sfx.exe'
$Sha256 = '4f6dadfdb2c9be5fc1938e30b635cb72bb4344c35e8b6fd225bc3250fcab5897'
$Packages = 'python openssh make cmake squashfs-tools mingw-w64-ucrt-x86_64-nodejs mingw-w64-ucrt-x86_64-ffmpeg'

function Stop-Setup([string]$Text) { Write-Host "`n$Text" -ForegroundColor Red; exit 1 }

if (-not [Environment]::Is64BitOperatingSystem -or [Environment]::OSVersion.Version.Build -lt 17763) {
    Stop-Setup 'The toolkit needs 64-bit Windows 10 (version 1809 or newer) or Windows 11.'
}
$Folder = [IO.Path]::GetFullPath($Folder)
$default = [IO.Path]::GetFullPath((Join-Path $env:LOCALAPPDATA 'eufyctl\msys64'))
# eufyctl.cmd reads a chosen folder from a file, and cmd.exe has no fixed encoding for that.
if ($Folder -ne $default -and $Folder -match '[^ -~]') { Stop-Setup 'Choose a folder without accented or special letters in its path.' }
$location = Join-Path $PSScriptRoot 'location.txt'
$bash = Join-Path $Folder 'usr\bin\bash.exe'
$log = Join-Path (Split-Path $Folder) 'setup.log'

function Invoke-Msys([string]$Script) {
    # A clean environment: the user's own PATH or HOME must not lead to other tools.
    $saved = @{}
    $values = @{ MSYSTEM = 'MSYS'; CHERE_INVOKING = '1'; MSYS2_PATH_TYPE = 'strict'; HOME = '/home/eufy'; LANG = 'C.UTF-8'; LC_ALL = $null; BASH_ENV = $null }
    foreach ($name in $values.Keys) { $saved[$name] = [Environment]::GetEnvironmentVariable($name); [Environment]::SetEnvironmentVariable($name, $values[$name]) }
    # Windows PowerShell drops double quotes inside arguments, so no script here may contain any.
    # A redirected error stream would count as a failure under 'Stop'; the exit code decides.
    $ErrorActionPreference = 'Continue'
    try { & $bash -lc $Script 2>&1 | ForEach-Object { "$_" } | Out-File -Append -Encoding utf8 $log; return $LASTEXITCODE }
    finally { foreach ($name in $saved.Keys) { [Environment]::SetEnvironmentVariable($name, $saved[$name]) } }
}

if (-not (Test-Path $bash)) {
    if ((Test-Path $Folder) -and (Get-ChildItem -Force $Folder | Select-Object -First 1)) { Stop-Setup "$Folder exists and is not empty. Delete it, or name another folder." }
    $parent = Split-Path $Folder
    if ((Split-Path -Leaf $Folder) -ne 'msys64') { Stop-Setup 'The folder must be called msys64, for example C:\Tools\eufyctl\msys64.' }
    New-Item -ItemType Directory -Force $parent | Out-Null
    $archive = Join-Path $parent 'msys2-base.sfx.exe'
    Write-Host '1/4 Downloading MSYS2 (41 MB)...'
    [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
    $ProgressPreference = 'SilentlyContinue'
    Invoke-WebRequest -UseBasicParsing $Url -OutFile $archive
    if ((Get-FileHash -Algorithm SHA256 $archive).Hash -ne $Sha256) { Remove-Item $archive; Stop-Setup 'The download does not match its checksum. Nothing was run.' }
    Write-Host "2/4 Unpacking to $Folder..."
    $unpack = Start-Process -FilePath $archive -ArgumentList '-y', "-o`"$parent`"" -WindowStyle Hidden -Wait -PassThru
    Remove-Item $archive
    if ($unpack.ExitCode -ne 0 -or -not (Test-Path $bash)) { Stop-Setup 'MSYS2 could not be unpacked.' }
} else { Write-Host "1/4 MSYS2 is already in $Folder." }

Write-Host '3/4 Installing the tools. This takes a few minutes...'
$null = Invoke-Msys 'true'
# The first run may replace the MSYS2 core and end itself; the second completes it.
$null = Invoke-Msys 'pacman -Syu --noconfirm --noprogressbar'
$code = Invoke-Msys "pacman -Syu --noconfirm --noprogressbar && pacman -S --needed --noconfirm --noprogressbar $Packages"
if ($code -ne 0) { Stop-Setup "The tools could not be installed. Details: $log" }

Write-Host '4/4 Protecting the private folder...'
# MSYS2 ignores Windows access rights unless told otherwise. Camera keys and sign-in data live in
# /home, so there its permissions are real, and nothing is inherited from the drive.
$table = Join-Path $Folder 'etc\fstab'
$mount = ((Join-Path $Folder 'home') -replace '\\', '/' -replace ' ', '\040') + ' /home ntfs binary,acl 0 0'
$lines = @(Get-Content $table | Where-Object { $_ -notmatch '\s/home\s' }) + $mount
[IO.File]::WriteAllText($table, ($lines -join "`n") + "`n")
$code = Invoke-Msys 'mkdir -p /home/eufy/.tmp && setfacl -b -k /home/eufy /home/eufy/.tmp && chmod 700 /home/eufy /home/eufy/.tmp && test $(stat -c %a /home/eufy/.tmp) = 700'
if ($code -ne 0) { Stop-Setup 'This drive cannot protect private files. Use a folder on an NTFS drive.' }
if ($Folder -ne $default) { [IO.File]::WriteAllText($location, "$Folder`r`n") } elseif (Test-Path $location) { Remove-Item $location }

& (Join-Path (Split-Path $PSScriptRoot) 'eufyctl.cmd') doctor
if ($LASTEXITCODE -ne 0) { Stop-Setup 'The tools are installed, but the check above found a problem.' }
Write-Host "`nReady. Next, in this folder: .\eufyctl.cmd install --name camera" -ForegroundColor Green
