# Arma el paquete de la Microsoft Store a partir de lo que deja Build-Installer.cmd.
# Los tres datos de identidad salen de Partner Center (Identidad del producto).
# Con los valores de prueba el paquete se arma, pero la tienda no lo acepta.
param(
    [string]$Name = 'Finily.Prueba',
    [string]$Publisher = 'CN=Prueba',
    [string]$PublisherName = 'Prueba',
    [string]$Stage = 'installer-files'
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$build = Join-Path $root 'build-windows'
$files = Join-Path $build 'msix-files'
$version = (Get-Content (Join-Path $build 'finily-version.txt') -TotalCount 1).Trim()

$kit = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.*\x64\makeappx.exe" |
    Sort-Object { [version]$_.Directory.Parent.Name } | Select-Object -Last 1
if (-not $kit) { throw 'Falta el Windows SDK (makeappx.exe)' }

Remove-Item -Recurse -Force $files -ErrorAction SilentlyContinue
Copy-Item -Recurse (Join-Path $build $Stage) $files
Copy-Item -Recurse (Join-Path $PSScriptRoot 'Assets') $files

$manifest = Get-Content -Raw -Encoding UTF8 (Join-Path $PSScriptRoot 'AppxManifest.xml')
$manifest = $manifest.Replace('@NAME@', $Name).Replace('@PUBLISHER@', $Publisher).
    Replace('@PUBLISHER_NAME@', $PublisherName).Replace('@VERSION@', "$version.0")
Set-Content -Encoding UTF8 (Join-Path $files 'AppxManifest.xml') $manifest

# El índice de recursos permite que Windows elija el icono según la escala.
$makepri = Join-Path $kit.DirectoryName 'makepri.exe'
$config = Join-Path $build 'priconfig.xml'
& $makepri createconfig /cf $config /dq es /o
if ($LASTEXITCODE) { throw 'makepri createconfig falló' }
& $makepri new /pr $files /cf $config /mn (Join-Path $files 'AppxManifest.xml') /of (Join-Path $files 'resources.pri') /o
if ($LASTEXITCODE) { throw 'makepri new falló' }

& $kit.FullName pack /d $files /p (Join-Path $build "Finily-$version-x64.msix") /o
if ($LASTEXITCODE) { throw 'makeappx falló' }
