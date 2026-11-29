# Engine360: create the self-signed package-signing certificate for Xbox Series X|S Developer Mode builds.
# Subject must match the manifest's Publisher (CN=Engine360 Developer). Written to build\xbox-series-cert\ (no password).
# The certificate is also added to CurrentUser\My, which is where Windows' New-SelfSignedCertificate creates it.
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
$dir=Join-Path $root 'build\xbox-series-cert'
New-Item -ItemType Directory -Force -Path $dir | Out-Null
$cert=New-SelfSignedCertificate -Type Custom -Subject 'CN=Engine360 Developer' -KeyUsage DigitalSignature `
  -FriendlyName 'Engine360 package signing (Developer Mode)' -CertStoreLocation 'Cert:\CurrentUser\My' `
  -TextExtension @('2.5.29.37={text}1.3.6.1.5.5.7.3.3','2.5.29.19={text}')
$pfx=Join-Path $dir 'Engine360Developer.pfx'
Export-PfxCertificate -Cert $cert -FilePath $pfx -Password (New-Object System.Security.SecureString) | Out-Null
"created $pfx (thumbprint $($cert.Thumbprint))"
