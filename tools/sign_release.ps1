[CmdletBinding()]
param(
    [string]$ReleaseDir = "",
    [string[]]$Files = @("BatteryMonitor.exe", "rapoo_core.dll"),
    [switch]$CreateDevCertIfMissing
)

$ErrorActionPreference = "Stop"

# Load the host's certificate provider before using its -CodeSigningCert parameter.
Import-Module (Join-Path $PSHOME 'Modules\Microsoft.PowerShell.Security\Microsoft.PowerShell.Security.psd1')

if ([string]::IsNullOrWhiteSpace($ReleaseDir)) {
    $ReleaseDir = Join-Path $PSScriptRoot "..\bin\Release"
}
$ReleaseDir = (Resolve-Path -LiteralPath $ReleaseDir).Path

$DevSubject = "CN=BatteryMonitor Local Code Signing"
$Cert = $null

function Get-StoreCodeSigningCert([string]$Thumbprint) {
    $clean = $Thumbprint -replace "\s", ""
    foreach ($store in "Cert:\CurrentUser\My", "Cert:\LocalMachine\My") {
        $candidate = Get-ChildItem $store -CodeSigningCert -ErrorAction SilentlyContinue |
            Where-Object { $_.Thumbprint -ieq $clean -and $_.HasPrivateKey }
        if ($candidate) { return $candidate | Select-Object -First 1 }
    }
    return $null
}

# Signing certificate selection:
#   1. BATTERYMONITOR_SIGN_PFX (+ optional BATTERYMONITOR_SIGN_PFX_PASSWORD)
#   2. BATTERYMONITOR_SIGN_THUMBPRINT (certificate installed with its private key)
#   3. An existing local development certificate
if ($env:BATTERYMONITOR_SIGN_PFX) {
    $pfx = (Resolve-Path -LiteralPath $env:BATTERYMONITOR_SIGN_PFX).Path
    $password = $env:BATTERYMONITOR_SIGN_PFX_PASSWORD
    $securePassword = New-Object System.Security.SecureString
    if ($password) {
        $password.ToCharArray() | ForEach-Object { $securePassword.AppendChar($_) }
    }
    $imported = Import-PfxCertificate -FilePath $pfx -CertStoreLocation "Cert:\CurrentUser\My" -Password $securePassword
    $Cert = Get-StoreCodeSigningCert $imported.Thumbprint
} elseif ($env:BATTERYMONITOR_SIGN_THUMBPRINT) {
    $Cert = Get-StoreCodeSigningCert $env:BATTERYMONITOR_SIGN_THUMBPRINT
} else {
    $Cert = Get-ChildItem "Cert:\CurrentUser\My" -CodeSigningCert -ErrorAction SilentlyContinue |
        Where-Object {
            $_.Subject -eq $DevSubject -and $_.HasPrivateKey -and
            $_.NotBefore -le (Get-Date) -and $_.NotAfter -gt (Get-Date)
        } | Sort-Object NotAfter -Descending | Select-Object -First 1
}

if (-not $Cert -and $CreateDevCertIfMissing) {
    Write-Host "No code-signing certificate configured; creating a local development certificate."
    $Cert = New-SelfSignedCertificate `
        -Type CodeSigningCert `
        -Subject $DevSubject `
        -FriendlyName "BatteryMonitor Local Code Signing" `
        -CertStoreLocation "Cert:\CurrentUser\My" `
        -KeyUsage DigitalSignature `
        -KeyExportPolicy Exportable `
        -NotAfter (Get-Date).AddYears(2)
}

if (-not $Cert) {
    throw "No code-signing certificate found. Set BATTERYMONITOR_SIGN_PFX or BATTERYMONITOR_SIGN_THUMBPRINT, or run with -CreateDevCertIfMissing."
}
if (-not $Cert.HasPrivateKey) {
    throw "The selected signing certificate has no private key: $($Cert.Subject) [$($Cert.Thumbprint)]"
}

if ($Cert.Subject -eq $DevSubject -and (
    -not (Test-Path "Cert:\CurrentUser\TrustedPublisher\$($Cert.Thumbprint)") -or
    -not (Test-Path "Cert:\CurrentUser\Root\$($Cert.Thumbprint)")
)) {
    # A self-signed development certificate is only trusted on this Windows account
    # after it is installed in both the user's root and trusted-publisher stores.
    $cerPath = Join-Path ([System.IO.Path]::GetTempPath()) "BatteryMonitorLocalSigning-$($Cert.Thumbprint).cer"
    Export-Certificate -Cert $Cert -FilePath $cerPath -Type CERT | Out-Null
    try {
        & certutil.exe -user -addstore -f TrustedPublisher $cerPath | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "certutil failed to install the development certificate into TrustedPublisher." }
        if (-not (Test-Path "Cert:\CurrentUser\Root\$($Cert.Thumbprint)")) {
            & certutil.exe -user -addstore -f Root $cerPath | Out-Null
            if ($LASTEXITCODE -ne 0) { throw "certutil failed to install the development certificate into Root." }
        }
    } finally {
        Remove-Item -LiteralPath $cerPath -Force -ErrorAction SilentlyContinue
    }
    Write-Host "Using local development certificate; this signature is trusted only on this Windows account."
}

$timestampServer = if ($env:BATTERYMONITOR_SIGN_TIMESTAMP) {
    $env:BATTERYMONITOR_SIGN_TIMESTAMP
} else {
    "http://timestamp.digicert.com"
}
if ($timestampServer -ieq "none") { $timestampServer = $null }

Write-Host ("Signing certificate: {0} [{1}]" -f $Cert.Subject, $Cert.Thumbprint)

foreach ($name in $Files) {
    $path = Join-Path $ReleaseDir $name
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "Signing target not found: $path"
    }

    $signArgs = @{
        FilePath    = $path
        Certificate = $Cert
        HashAlgorithm = "SHA256"
    }
    if ($timestampServer) {
        $signArgs.TimestampServer = $timestampServer
        try {
            $result = Set-AuthenticodeSignature @signArgs -ErrorAction Stop
        } catch {
            Write-Warning "Timestamp server failed: $($_.Exception.Message). Signing without a timestamp."
            $signArgs.Remove("TimestampServer")
            $result = Set-AuthenticodeSignature @signArgs -ErrorAction Stop
        }
    } else {
        $result = Set-AuthenticodeSignature @signArgs -ErrorAction Stop
    }

    $verify = Get-AuthenticodeSignature -FilePath $path
    if ($verify.Status -ne "Valid") {
        throw "Signature verification failed for ${name}: $($verify.Status) - $($verify.StatusMessage)"
    }
    Write-Host ("Signed and verified: {0} [{1}]" -f $name, $verify.SignatureType)
}
