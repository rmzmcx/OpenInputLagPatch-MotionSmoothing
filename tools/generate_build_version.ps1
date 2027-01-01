param(
    [Parameter(Mandatory)][string]$Project,
    [Parameter(Mandatory)][string]$Configuration,
    [Parameter(Mandatory)][string]$Output
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$version = [IO.File]::ReadAllText("$root\VERSION").Trim()
if ($version -notmatch '^\d+(\.\d+)+$') {
    throw 'VERSION must contain a numeric version such as 2.0'
}

function Invoke-VersionGit {
    & git -C $root -c core.quotepath=false @args
    if ($LASTEXITCODE -ne 0) { throw 'Cannot read Git build information' }
}

function Get-TestVersion {
    [Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
    $head = Invoke-VersionGit rev-parse --short=7 HEAD
    $inputs = @($Project, 'VERSION', 'tools/build_version.targets', 'tools/generate_build_version.ps1')
    $paths = @(
        Invoke-VersionGit diff --no-renames --name-only HEAD -- @inputs
        Invoke-VersionGit ls-files --others --exclude-standard -- @inputs
    ) | Where-Object {
        $_ -eq 'VERSION' -or $_ -match '\.(c|cpp|cc|cxx|h|hpp|inc|inl|def|rc|hlsl|lib|vcxproj|props|targets|ps1)$'
    }
    if (!$paths) { return $head }

    # Use the actual working files so staging alone never changes the ID.
    [string[]]$ordered = $paths
    [Array]::Sort($ordered, [StringComparer]::Ordinal)
    $sha = [Security.Cryptography.SHA256]::Create()
    try {
        $entries = foreach ($path in $ordered) {
            $file = Join-Path $root $path
            $digest = if ([IO.File]::Exists($file)) {
                [BitConverter]::ToString($sha.ComputeHash([IO.File]::ReadAllBytes($file)))
            } else { 'deleted' }
            "$path $digest"
        }
        $bytes = [Text.Encoding]::UTF8.GetBytes(($entries -join [char]10))
        $id = [BitConverter]::ToString($sha.ComputeHash($bytes)).Replace('-', '').Substring(0, 7)
        return "$head+" + $id.ToLowerInvariant()
    } finally {
        $sha.Dispose()
    }
}

$lines = @('#pragma once', ('#define OILP_VERSION "v{0}"' -f $version))
if ($Configuration -in 'Developer', 'Debug') {
    $lines += '#define OILP_TEST_VERSION "{0}"' -f (Get-TestVersion)
}
$header = ($lines -join [Environment]::NewLine) + [Environment]::NewLine
$Output = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Output)
if (![IO.File]::Exists($Output) -or [IO.File]::ReadAllText($Output) -cne $header) {
    [IO.File]::WriteAllText($Output, $header, [Text.Encoding]::ASCII)
}
