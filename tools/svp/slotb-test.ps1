param(
    [ValidateSet('Verify','Prepare','Flash','Reboot')][string]$Phase = 'Verify',
    [Parameter(Mandatory=$true)][string]$Serial,
    [string]$ImageDir = (Join-Path (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path 'out\usbcon'),
    [string]$LogDir = (Join-Path (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path ('docs\logs\slotb-' + (Get-Date -Format 'yyyyMMdd-HHmmss')))
)
# Verify is offline. Prepare reboots Android to fastbootd; Flash writes eMMC.
# Obtain fresh operator approval before Prepare/Flash for every new bundle.
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$sdk = if ($env:ANDROID_HOME) { Join-Path $env:ANDROID_HOME 'platform-tools' }
       elseif ($env:LOCALAPPDATA) { Join-Path $env:LOCALAPPDATA 'Android\Sdk\platform-tools' }
       else { '' }
$adb = if ($sdk -and (Test-Path (Join-Path $sdk 'adb.exe'))) { Join-Path $sdk 'adb.exe' } else { 'adb' }
$fastboot = if ($sdk -and (Test-Path (Join-Path $sdk 'fastboot.exe'))) { Join-Path $sdk 'fastboot.exe' } else { 'fastboot' }
$serial = $Serial
$folder = (Resolve-Path -LiteralPath $ImageDir).Path
$logDir = $LogDir
New-Item -ItemType Directory -Force -Path $logDir | Out-Null
$log = Join-Path $logDir 'flash.log'
function Record([string]$Text) {
    $line = "$(Get-Date -Format o) $Text"
    Add-Content -LiteralPath $log -Value $line
    Write-Output $line
}
function Fb([string[]]$Arguments) {
    $output = (& $fastboot -s $serial @Arguments 2>&1 | Out-String).Trim()
    $code = $LASTEXITCODE
    if ($code -ne 0 -or $output -match '(?i)FAILED|error:') {
        throw "fastboot $Arguments failed ($code): $output"
    }
    return $output
}
function Get-FbValue([string]$Name) {
    $output = Fb @('getvar', $Name)
    $pattern = '(?m)^(?:\(bootloader\)\s*)?' + [regex]::Escape($Name) + ':\s*([^\r\n]+)'
    if ($output -notmatch $pattern) { throw "Cannot parse $Name : $output" }
    return $Matches[1].Trim()
}
function CheckImages {
    $plan = Get-Content -Raw -LiteralPath (Join-Path $folder 'test-plan.json') | ConvertFrom-Json
    foreach ($entry in $plan.images.PSObject.Properties) {
        $path = Join-Path $folder $entry.Name
        if ((Get-Item -LiteralPath $path).Length -ne $entry.Value.bytes -or
            (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash -ine $entry.Value.sha256) {
            throw "Image mismatch: $($entry.Name)"
        }
    }
    Record 'All test-plan image sizes and SHA-256 hashes match'
}
function CheckFastboot {
    foreach ($item in @(
        @('is-userspace','yes'), @('product','adt3'),
        @('current-slot','a'), @('snapshot-update-status','none')
    )) {
        $value = Get-FbValue $item[0]
        Record "$($item[0]) = $value"
        if ($value -ine $item[1]) { throw "Unexpected $($item[0])" }
    }
    foreach ($part in @('boot_b','vendor_boot_b','init_boot_b')) {
        $raw = Get-FbValue "partition-size:$part"
        $size = [Convert]::ToInt64(($raw -replace '^0x',''),16)
        $file = switch ($part) {
            'boot_b' { 'boot-hy320f-arm64.img' }
            'vendor_boot_b' { 'vendor_boot-hy320f-arm64.img' }
            'init_boot_b' { 'init_boot-hy320f-arm64.img' }
        }
        Record "$part size = $raw"
        if ((Get-Item -LiteralPath (Join-Path $folder $file)).Length -gt $size) {
            throw "Image too large: $part"
        }
    }
    $miscSize = Get-FbValue 'partition-size:misc'
    if ([Convert]::ToInt64(($miscSize -replace '^0x',''),16) -lt 4096) {
        throw 'Invalid misc size'
    }
    Record "misc size = $miscSize"
}
Record "Phase $Phase"
switch ($Phase) {
    'Verify' { CheckImages; Record 'Offline verification finished; no device commands issued' }
    'Prepare' {
        CheckImages
        $devices = & $adb devices -l 2>&1 | Out-String
        if ($devices -notmatch "(?m)^$([regex]::Escape($serial))\s+device\b") {
            throw 'Expected projector is not available over adb'
        }
        $build = ((& $adb -s $serial shell getprop ro.build.display.id) | Out-String).Trim()
        $slot = ((& $adb -s $serial shell getprop ro.boot.slot_suffix) | Out-String).Trim()
        $boot = ((& $adb -s $serial shell getprop sys.boot_completed) | Out-String).Trim()
        Record "Android build=$build slot=$slot boot_completed=$boot"
        if ($build -ne 'Projector_20260312.160337' -or $slot -ne '_a' -or $boot -ne '1') {
            throw 'Unexpected Android identity or incomplete boot'
        }
        & $adb -s $serial reboot fastboot
        if ($LASTEXITCODE -ne 0) { throw 'adb reboot fastboot failed' }
        $seen = $false
        for ($i = 0; $i -lt 60; $i++) {
            Start-Sleep -Seconds 2
            $output = & $fastboot devices 2>&1 | Out-String
            if ($output -match "(?m)^$([regex]::Escape($serial))\s+fastboot\b") { $seen = $true; break }
        }
        if (-not $seen) { throw 'Expected projector did not enter fastbootd' }
        CheckFastboot
        Record 'Ready for approved Flash; Prepare rebooted Android but wrote no partitions'
    }
    'Flash' {
        CheckImages
        CheckFastboot
        foreach ($item in @(
            @('boot_b','boot-hy320f-arm64.img'),
            @('vendor_boot_b','vendor_boot-hy320f-arm64.img'),
            @('init_boot_b','init_boot-hy320f-arm64.img'),
            @('misc','misc-one-shot.bin')
        )) {
            Record "WRITE $($item[0]) from $($item[1])"
            $output = Fb @('flash', $item[0], (Join-Path $folder $item[1]))
            Record $output
        }
        Record 'All four writes finished; unit remains in fastbootd'
    }
    'Reboot' {
        Record (Fb @('reboot'))
    }
}
