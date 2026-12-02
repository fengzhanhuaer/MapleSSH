<#
.SYNOPSIS
Install or update maplessh-mcp from GitHub, or from a local skill directory.
.EXAMPLE
& ./Install-MapleSshSkill.ps1
.EXAMPLE
& ./Install-MapleSshSkill.ps1 -SourcePath ./skills/maplessh-mcp
.EXAMPLE
& ./Install-MapleSshSkill.ps1 -Ref main -WhatIf
#>
[CmdletBinding(SupportsShouldProcess)]
param(
    [string]$SourcePath,
    [ValidatePattern('^[^-\s][^\s]*$')]
    [string]$Ref = 'main',
    [string]$SkillsRoot
)
$ErrorActionPreference = 'Stop'
$repository = 'https://github.com/fengzhanhuaer/MapleSSH.git'
if (-not $SkillsRoot) {
    $codexRoot = if ($env:CODEX_HOME) { $env:CODEX_HOME } else { Join-Path $HOME '.codex' }
    $SkillsRoot = Join-Path $codexRoot 'skills'
}
$root = [IO.Path]::GetFullPath($SkillsRoot).TrimEnd('\', '/')
$rootParent = [IO.Directory]::GetParent($root)
if (-not $rootParent) { throw 'SkillsRoot must not be a filesystem root.' }
$destination = Join-Path $root 'maplessh-mcp'
$sourceLabel = if ($SourcePath) { $SourcePath } else { "$repository ($Ref)" }
if (-not $PSCmdlet.ShouldProcess($destination, "Install/update from $sourceLabel; preserve previous version in skill-backups")) { return }

function Invoke-GitChecked([string[]]$GitArguments) {
    # Windows PowerShell represents native stderr (including clone progress) as
    # ErrorRecord objects. Judge Git by its exit code, not progress on stderr.
    $ErrorActionPreference = 'Continue'
    $log = & git @GitArguments 2>&1 | Out-String
    if ($LASTEXITCODE -ne 0) { throw "Git failed: $log" }
    $log.Trim()
}

function Assert-Skill([string]$Path) {
    foreach ($file in @('SKILL.md', 'agents/openai.yaml', 'scripts/Invoke-MapleSshMcp.ps1', 'scripts/Install-MapleSshSkill.ps1')) {
        if (-not (Test-Path -LiteralPath (Join-Path $Path $file) -PathType Leaf)) {
            throw "Incomplete skill: missing $file"
        }
    }
    $entrypoint = Get-Content -LiteralPath (Join-Path $Path 'SKILL.md') -Raw
    if ($entrypoint -notmatch '(?ms)\A---\r?\n.*?^name:\s*maplessh-mcp\s*\r?$.*?^---\s*\r?$') {
        throw 'Invalid maplessh-mcp skill frontmatter.'
    }
    $linked = Get-ChildItem -LiteralPath $Path -Force -Recurse | Where-Object { $_.Attributes -band [IO.FileAttributes]::ReparsePoint }
    if ((Get-Item -LiteralPath $Path).Attributes -band [IO.FileAttributes]::ReparsePoint -or $linked) {
        throw 'Skill source must contain regular files and directories, without links.'
    }
}

$id = [guid]::NewGuid().ToString('N')
$work = Join-Path ([IO.Path]::GetTempPath()) "maplessh-skill-$id"
$backupRoot = Join-Path $rootParent.FullName 'skill-backups'
$staging = Join-Path $backupRoot ".maplessh-stage-$id"
$backup = $null
$commit = $null
try {
    if ($SourcePath) {
        $source = (Resolve-Path -LiteralPath $SourcePath).ProviderPath
    } else {
        Get-Command git -ErrorAction Stop | Out-Null
        New-Item -ItemType Directory -Path $work | Out-Null
        $checkout = Join-Path $work 'repository'
        Invoke-GitChecked @('clone', '--depth', '1', '--filter=blob:none', '--sparse', '--branch', $Ref, '--', $repository, $checkout) | Out-Null
        Invoke-GitChecked @('-C', $checkout, 'sparse-checkout', 'set', 'skills/maplessh-mcp') | Out-Null
        $commit = Invoke-GitChecked @('-C', $checkout, 'rev-parse', 'HEAD')
        $source = Join-Path $checkout 'skills/maplessh-mcp'
    }
    if ([IO.Path]::GetFullPath($source).TrimEnd('\', '/') -eq $destination) {
        throw 'Local source is already the installed skill. Omit SourcePath to update from GitHub.'
    }
    Assert-Skill $source
    if (Test-Path -LiteralPath $destination) {
        $installed = Get-Item -LiteralPath $destination -Force
        if (-not $installed.PSIsContainer -or ($installed.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw 'Destination must be a regular skill directory.'
        }
    }
    New-Item -ItemType Directory -Path $root, $backupRoot -Force | Out-Null
    Copy-Item -LiteralPath $source -Destination $staging -Recurse -Force
    Assert-Skill $staging
    @{
        repository = $repository; ref = $Ref; commit = $commit
        source = $sourceLabel; installedAtUtc = [DateTime]::UtcNow.ToString('o')
    } | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $staging '.maplessh-source.json') -Encoding UTF8
    if (Test-Path -LiteralPath $destination) {
        $backup = Join-Path $backupRoot ('maplessh-mcp-' + [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss') + '-' + $id)
        Move-Item -LiteralPath $destination -Destination $backup
    }
    try {
        Move-Item -LiteralPath $staging -Destination $destination
    } catch {
        if ($backup -and -not (Test-Path -LiteralPath $destination)) {
            Move-Item -LiteralPath $backup -Destination $destination
        }
        throw
    }
    [pscustomobject]@{ Destination = $destination; BackupPath = $backup; Repository = $repository; Ref = $Ref; Commit = $commit }
} finally {
    # Delete only the two explicitly named, per-invocation scratch directories.
    foreach ($scratch in @($work, $staging)) {
        $resolved = [IO.Path]::GetFullPath($scratch)
        $parent = [IO.Path]::GetDirectoryName($resolved)
        $expectedParent = if ($scratch -eq $work) { [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\', '/') } else { $backupRoot }
        if ($parent -eq $expectedParent -and (Test-Path -LiteralPath $resolved)) {
            Remove-Item -LiteralPath $resolved -Recurse -Force
        }
    }
}
