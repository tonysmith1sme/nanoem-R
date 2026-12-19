$ErrorActionPreference = 'Stop'
$root = Join-Path $PSScriptRoot '../build/ffmpeg-win64'
$archive = "$root.zip"
$url = 'https://github.com/FFmpeg-Builds/FFmpeg-Builds/releases/download/autobuild-2026-12-18-12-47/ffmpeg-n8.1.4-43-gfc652537fd-win64-gpl-shared-8.1.zip'
$sha256 = 'a3fc0a4f0a0ca3da9bd64f841b7c411c577041c1e14581f0c1ae5aa27a0be5de'
New-Item -ItemType Directory -Force -Path $root | Out-Null
if (!(Test-Path -LiteralPath $archive) -or (Get-FileHash $archive).Hash -ne $sha256) {
    curl.exe --fail --location --silent --show-error --retry 3 --output $archive $url
    if ($LASTEXITCODE -ne 0) { throw 'FFmpeg download failed' }
}
if ((Get-FileHash $archive).Hash -ne $sha256) { throw 'FFmpeg archive checksum mismatch' }
tar.exe -xf $archive -C $root --strip-components 1
if ($LASTEXITCODE -ne 0) { throw 'FFmpeg extraction failed' }
