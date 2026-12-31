# Installs Doc Post for the current user: the program in its own folder, an icon on the desktop and in the Start menu,
# and the window for REAPER in its Scripts folder when REAPER is there.
param(
  [string]$Target = "$env:USERPROFILE\DocPost",
  [string]$Scripts = "$env:APPDATA\REAPER\Scripts\Doc Post",
  [string[]]$Icons = @([Environment]::GetFolderPath('Desktop'), [Environment]::GetFolderPath('Programs')),
  [string]$Sounds = (Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'Doc Post Sounds'),
  [switch]$NoBrowser,
  [string]$Python = ""
)
$ErrorActionPreference = 'Stop'

if (-not $Python) {
  # The Microsoft Store copy of Python is skipped: it redirects folders and breaks the private environment.
  $found = @(Get-ChildItem "$env:LOCALAPPDATA\Programs\Python\Python3*\python.exe", "$env:ProgramFiles\Python3*\python.exe" -ErrorAction SilentlyContinue)
  $Python = ($found | Where-Object { [int]($_.Directory.Name -replace '\D') -ge 312 } | Sort-Object { [int]($_.Directory.Name -replace '\D') } -Descending | Select-Object -First 1).FullName
  if (-not $Python) { throw 'Python 3.12 or newer from python.org is needed.' }
}

Write-Host "Engine: $Target"
New-Item -ItemType Directory -Force $Target | Out-Null
foreach ($item in 'docpost', 'browser', 'start.py', 'requirements.txt', 'Doc Post.ico') {
  Copy-Item -Recurse -Force (Join-Path $PSScriptRoot $item) $Target
}
# The list of channels may have been added to: it is never replaced.
if (-not (Test-Path "$Target\places.txt")) { Copy-Item "$PSScriptRoot\places.txt" $Target }
$own = Join-Path $Target 'python'
if (-not (Test-Path "$own\Scripts\pythonw.exe")) {
  & $Python -m venv $own
  if ($LASTEXITCODE) { throw 'The private Python environment could not be made.' }
}
Write-Host 'Fetching the libraries (about 100 MB the first time)...'
& "$own\Scripts\python.exe" -m pip install --quiet --disable-pip-version-check -r "$Target\requirements.txt"
if ($LASTEXITCODE) { throw 'The libraries could not be installed.' }

# The button in the browser. Only this extension may start the downloader, and only the current user gets it.
$plain = New-Object Text.UTF8Encoding $false
New-Item -ItemType Directory -Force $Sounds | Out-Null
[IO.File]::WriteAllText("$Target\sounds.txt", $Sounds, $plain)
[IO.File]::WriteAllText("$Target\browser.cmd", "@echo off`r`n`"%~dp0python\Scripts\python.exe`" -u `"%~dp0start.py`" browser`r`n", $plain)
$allowed = @{ name = 'com.docpost.sounds'; description = 'Doc Post Sounds'; path = "$Target\browser.cmd"; type = 'stdio'
              allowed_origins = @('chrome-extension://ejjbnkhbkgmcojkbigjgdpahgmdefhem/') }
[IO.File]::WriteAllText("$Target\browser.json", ($allowed | ConvertTo-Json), $plain)
if (-not $NoBrowser) {
  foreach ($browser in 'Microsoft\Edge', 'Google\Chrome') {
    $key = "HKCU:\Software\$browser\NativeMessagingHosts\com.docpost.sounds"
    New-Item -Force $key | Out-Null
    Set-Item $key "$Target\browser.json"
  }
}

$reaper = Split-Path (Split-Path $Scripts)
if ((Test-Path $reaper) -or $PSBoundParameters.ContainsKey('Scripts')) {
  New-Item -ItemType Directory -Force $Scripts | Out-Null
  Copy-Item -Force "$PSScriptRoot\reaper\*.lua" $Scripts
  $text = "python=$own\Scripts\pythonw.exe`nengine=$Target`nsounds=$Sounds`n"
  [IO.File]::WriteAllText("$Scripts\Doc Post.config", $text, (New-Object Text.UTF8Encoding $false))
}
$shell = New-Object -ComObject WScript.Shell
foreach ($folder in $Icons) {
  $link = $shell.CreateShortcut((Join-Path $folder 'Doc Post.lnk'))
  $link.TargetPath = "$own\Scripts\pythonw.exe"
  $link.Arguments = "`"$Target\start.py`""
  $link.WorkingDirectory = $Target
  $link.IconLocation = "$Target\Doc Post.ico"
  $link.Description = 'The sound of a documentary film in one go'
  $link.Save()
}

& "$own\Scripts\python.exe" "$Target\start.py" --help | Out-Null
if ($LASTEXITCODE) { throw 'The engine does not start.' }
$tools = "$env:LOCALAPPDATA\YT-Grab\ffmpeg.exe", "$env:DOCPOST_FFMPEG\ffmpeg.exe" | Where-Object { Test-Path $_ }
if (-not $tools -and -not (Get-Command ffmpeg -ErrorAction SilentlyContinue)) {
  Write-Warning 'ffmpeg is missing and Doc Post needs it. Install it with: winget install Gyan.FFmpeg'
}
if (-not (Test-Path "$env:LOCALAPPDATA\YT-Grab\yt-dlp.exe") -and -not (Get-Command yt-dlp -ErrorAction SilentlyContinue)) {
  Write-Warning 'yt-dlp is missing, and the button in the browser needs it. Install it with: winget install yt-dlp.yt-dlp'
}
Write-Host ''
Write-Host 'Installed. Open Doc Post from its icon, or drop a film on the icon.'
if (Test-Path "$Scripts\Doc Post.lua") {
  Write-Host 'To have it inside REAPER as well: Actions > Show action list > New action > Load ReaScript, and choose'
  Write-Host "  $Scripts\Doc Post.lua"
}
