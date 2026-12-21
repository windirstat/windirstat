function Invoke-GitHubCli
{
    param([Parameter(Mandatory = $true)] [string[]] $Arguments)

    $Output = & gh @Arguments 2>&1
    If ($LASTEXITCODE -ne 0)
    {
        Throw "GitHub CLI failed: $($Output -join [Environment]::NewLine)"
    }

    return $Output -join "`n"
}
