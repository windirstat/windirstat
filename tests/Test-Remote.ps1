#Requires -Version 7.6
param(
    [string] $ExePath,
    [string] $Scenario = 'remote.*',
    [string] $OutputPath,
    [switch] $KeepArtifacts,
    [ValidateRange(1, 100)] [int] $Repeat = 1
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Harness/Storage.ps1')
Invoke-StorageSuite $Scenario $ExePath $OutputPath -KeepArtifacts:$KeepArtifacts -Repeat $Repeat
exit $LASTEXITCODE
