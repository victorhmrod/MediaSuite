param([switch]$SkipBuild)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (-not $SkipBuild) {
    & "$PSScriptRoot\build-suite.cmd"
    if ($LASTEXITCODE -ne 0) { throw 'Build failed.' }
}
$qtDir = $env:LOCALFLIX_QT_DIR
if (-not $qtDir) { $qtDir = 'D:\Qt\6.7.3\msvc2019_64' }
$version = (Select-String -LiteralPath "$repo\CMakeLists.txt" -Pattern 'project\(MediaSuite VERSION ([0-9.]+)').Matches.Groups[1].Value
$output = Join-Path $repo "dist\MediaSuite-$version"
New-Item -ItemType Directory -Force $output | Out-Null
Copy-Item -LiteralPath "$repo\build\suite\MediaSuite.exe","$repo\build\suite\MediaSuiteMcp.exe","$repo\build\suite\libmpv-2.dll" -Destination $output
& "$qtDir\bin\windeployqt.exe" --release --no-translations --compiler-runtime "$output\MediaSuite.exe"
if ($LASTEXITCODE -ne 0) { throw 'Qt deployment failed.' }
# MEDIA_SUITE_PYTHON selects the Python that is bundled with the download engine. Websites such as TikTok
# refuse an old yt-dlp, so the build stops when that Python has one older than requirements.txt asks for.
$workerPython = $env:MEDIA_SUITE_PYTHON
if (-not $workerPython) { $workerPython = 'python' }
$requiredYtDlp = [version](Select-String -LiteralPath "$repo\requirements.txt" -Pattern '^yt-dlp\S*>=([0-9.]+)').Matches.Groups[1].Value
$bundledYtDlp = [version](& $workerPython -c "import yt_dlp.version; print(yt_dlp.version.__version__)")
if (-not $bundledYtDlp -or $bundledYtDlp -lt $requiredYtDlp) {
    throw "yt-dlp $requiredYtDlp or later is required, found '$bundledYtDlp'. Run: python -m pip install -U 'yt-dlp[default]'"
}
& $workerPython -m PyInstaller --noconfirm --clean --onedir --console --name download-worker `
    --collect-all yt_dlp --collect-all yt_dlp_ejs `
    --distpath "$repo\build\suite-worker-dist" --workpath "$repo\build\suite-worker" `
    --specpath "$repo\build" "$repo\suite\download_worker.py"
if ($LASTEXITCODE -ne 0) { throw 'Download engine packaging failed.' }
New-Item -ItemType Directory -Force "$output\worker" | Out-Null
Copy-Item -Path "$repo\build\suite-worker-dist\download-worker\*" -Destination "$output\worker" -Recurse -Force
foreach ($tool in @('ffmpeg.exe', 'ffprobe.exe')) {
    $command = Get-Command $tool -ErrorAction SilentlyContinue
    if (-not $command) { continue }
    $toolFile = Get-Item -LiteralPath $command.Source
    if ($toolFile.LinkType) {
        # ResolveLinkTarget needs PowerShell 7; Windows PowerShell 5.1 exposes the target path instead.
        if ($toolFile.PSObject.Methods['ResolveLinkTarget']) { $toolFile = $toolFile.ResolveLinkTarget($true) }
        else { $toolFile = Get-Item -LiteralPath @($toolFile.Target)[0] }
    }
    Copy-Item -LiteralPath $toolFile.FullName -Destination "$output\$tool" -Force
    $toolLicense = Join-Path $toolFile.Directory.Parent.FullName 'LICENSE'
    if (Test-Path -LiteralPath $toolLicense) { Copy-Item -LiteralPath $toolLicense -Destination "$output\LICENSE-FFmpeg.txt" -Force }
}
Copy-Item -LiteralPath "$repo\LICENSE" -Destination "$output\LICENSE-AGPL.txt"
Copy-Item -LiteralPath "$repo\suite\vendor\localflix\LICENSE" -Destination "$output\LICENSE-LocalFlix.txt"
Copy-Item -LiteralPath "$repo\suite\vendor\magnify\LICENSE" -Destination "$output\LICENSE-MagnifyFactory.txt"
Copy-Item -LiteralPath "$repo\THIRD_PARTY_NOTICES.md","$repo\suite\README.md" -Destination $output
# The Chrome extension ships beside the app for "Load unpacked", and as a Web Store upload.
$extension = Join-Path $output 'chrome-extension'
if (Test-Path -LiteralPath $extension) { Remove-Item -LiteralPath $extension -Recurse -Force }
Copy-Item -LiteralPath "$repo\extension" -Destination $extension -Recurse
python "$repo\tools\package_extension.py" "$repo\dist"
if ($LASTEXITCODE -ne 0) { throw 'Extension packaging failed.' }
# Claude Desktop extension: the connector with its own runtime DLLs.
python "$repo\tools\package_mcpb.py" $output "$repo\dist" $version
if ($LASTEXITCODE -ne 0) { throw 'Claude extension packaging failed.' }
Compress-Archive -LiteralPath $output -DestinationPath "$repo\dist\MediaSuite-$version-win64.zip" -Force
Write-Host "Ready: $output\MediaSuite.exe"
