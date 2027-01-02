# Instala el paquete de la tienda como lo haría un usuario y comprueba que funciona.
# Solo para el Windows de GitHub: firma con un certificado de prueba y mueve el ratón.
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$build = Join-Path $root 'build-windows'
$msix = (Get-ChildItem $build -Filter '*.msix' | Select-Object -First 1).FullName
$identity = ([xml](Get-Content -Raw "$build\msix-files\AppxManifest.xml")).Package.Identity
$signtool = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.*\x64\signtool.exe" |
    Sort-Object { [version]$_.Directory.Parent.Name } | Select-Object -Last 1

Add-Type -AssemblyName System.Windows.Forms, System.Drawing
function Shot($name) {
    $area = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
    $image = New-Object System.Drawing.Bitmap $area.Width, $area.Height
    [System.Drawing.Graphics]::FromImage($image).CopyFromScreen(0, 0, 0, 0, $image.Size)
    $image.Save("$build\programa-tienda-$name.png")
}
Add-Type @'
using System.Runtime.InteropServices;
public static class Mouse {
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern void mouse_event(int f, int x, int y, int d, int e);
}
'@
function Draw {
    $area = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
    $x = [int]($area.Width / 2); $y = [int]($area.Height / 2)
    [Mouse]::SetCursorPos($x, $y) | Out-Null; Start-Sleep -Milliseconds 300
    [Mouse]::mouse_event(2, 0, 0, 0, 0)
    foreach ($i in 1..30) { [Mouse]::SetCursorPos($x + 6 * $i, $y + [int](60 * [Math]::Sin($i / 4))) | Out-Null; Start-Sleep -Milliseconds 20 }
    [Mouse]::mouse_event(4, 0, 0, 0, 0); Start-Sleep 2
}
function WaitWindow {
    foreach ($i in 1..60) {
        Start-Sleep -Milliseconds 500
        $app = Get-Process finily -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object -First 1
        if ($app) { Start-Sleep 4; return $app }
    }
    Shot 'falla'
    throw 'The Store package did not open'
}

# Sin la versión del instalador: así el .finily solo lo puede abrir el paquete.
Get-Process finily -ErrorAction SilentlyContinue | Stop-Process -Force
$old = "$env:LOCALAPPDATA\Programs\Finily\Desinstalar.exe"
if (Test-Path $old) {
    Start-Process $old -ArgumentList '/S' -Wait
    foreach ($i in 1..40) { if (-not (Test-Path "$env:LOCALAPPDATA\Programs\Finily\app\finily.exe")) { break }; Start-Sleep -Milliseconds 500 }
    if (Test-Path "$env:LOCALAPPDATA\Programs\Finily\app\finily.exe") { throw 'The uninstaller left finily.exe' }
}

$cert = New-SelfSignedCertificate -Type Custom -Subject $identity.Publisher -KeyUsage DigitalSignature -CertStoreLocation 'Cert:\CurrentUser\My' `
    -TextExtension @('2.5.29.37={text}1.3.6.1.5.5.7.3.3', '2.5.29.19={text}')
Export-Certificate -Cert $cert -FilePath "$build\prueba.cer" | Out-Null
Import-Certificate -FilePath "$build\prueba.cer" -CertStoreLocation 'Cert:\LocalMachine\TrustedPeople' | Out-Null
$signed = "$build\firmado\Finily.msix"
New-Item -ItemType Directory -Force (Split-Path $signed) | Out-Null
Copy-Item $msix $signed
& $signtool.FullName sign /fd SHA256 /sha1 $cert.Thumbprint $signed
if ($LASTEXITCODE) { throw 'signtool failed' }
Add-AppxPackage $signed
$package = Get-AppxPackage -Name $identity.Name
if (-not $package) { throw 'The package was not installed' }
Write-Host "Instalado: $($package.PackageFullName)"

# 1. Abre desde el menú Inicio, escribe en una hoja y la guarda en Documentos.
Start-Process "shell:AppsFolder\$($package.PackageFamilyName)!Finily"
$app = WaitWindow
if ($app.Path -notlike "$($package.InstallLocation)*") { throw "Opened from $($app.Path)" }
Shot '1-abrir'
(New-Object -ComObject WScript.Shell).AppActivate($app.Id) | Out-Null
[System.Windows.Forms.SendKeys]::SendWait('{ESC}'); Start-Sleep 7 # bienvenida: salta al final
$area = [System.Windows.Forms.Screen]::PrimaryScreen.WorkingArea
[Mouse]::SetCursorPos([int]($area.Width / 2), [int]($area.Height * 0.89 - 25)) | Out-Null; Start-Sleep -Milliseconds 400 # «Empezar»
[Mouse]::mouse_event(2, 0, 0, 0, 0); Start-Sleep -Milliseconds 80; [Mouse]::mouse_event(4, 0, 0, 0, 0); Start-Sleep 3
Shot '1-inicio'
[System.Windows.Forms.SendKeys]::SendWait('^n'); Start-Sleep 3
Draw
Shot '2-hoja'
$app.CloseMainWindow() | Out-Null
if (-not $app.WaitForExit(15000)) { Shot 'falla'; throw 'The Store version did not close' }

$docs = Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'Finily'
$book = Get-ChildItem $docs -Filter '*.finily' -ErrorAction SilentlyContinue | Sort-Object LastWriteTime | Select-Object -Last 1 -ExpandProperty FullName
if (-not $book) { throw "The Store version saved nothing in $docs" }
Write-Host "Guardado: $book"

# 2. Doble clic en ese cuaderno.
Start-Process $book
$app = WaitWindow
Shot '3-cuaderno'
Write-Host "Título: $($app.MainWindowTitle)"
$app.CloseMainWindow() | Out-Null
if (-not $app.WaitForExit(15000)) { $app | Stop-Process -Force }

# 3. Al desinstalar, los cuadernos se quedan.
Remove-AppxPackage $package.PackageFullName
if (Get-AppxPackage -Name $identity.Name) { throw 'The package was not removed' }
if (-not (Test-Path $book)) { throw 'Uninstalling deleted the notebooks' }
Write-Host 'Paquete de la tienda: instala, abre, abre cuadernos y se quita sin borrar nada.'
