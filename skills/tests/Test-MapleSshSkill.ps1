[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$installer = Join-Path $PSScriptRoot '../maplessh-mcp/scripts/Install-MapleSshSkill.ps1'
$sandbox = Join-Path ([IO.Path]::GetTempPath()) ('maplessh-skill-test-' + [guid]::NewGuid().ToString('N'))
function Assert($condition, $message) { if (-not $condition) { throw $message } }
try {
    $source = Join-Path $sandbox 'source'
    $skillsRoot = Join-Path $sandbox 'codex/skills'
    New-Item -ItemType Directory -Path "$source/scripts", "$source/agents" -Force | Out-Null
    Set-Content "$source/SKILL.md" "---`nname: maplessh-mcp`ndescription: Test fixture`n---`nVersion one"
    Set-Content "$source/scripts/Invoke-MapleSshMcp.ps1" '# fixture'
    Set-Content "$source/scripts/Install-MapleSshSkill.ps1" '# fixture'
    Set-Content "$source/agents/openai.yaml" 'interface: {}'
    & $installer -SourcePath $source -SkillsRoot $skillsRoot -WhatIf
    Assert (-not (Test-Path "$skillsRoot/maplessh-mcp")) 'WhatIf modified the destination.'
    $first = & $installer -SourcePath $source -SkillsRoot $skillsRoot
    Assert (Test-Path "$($first.Destination)/SKILL.md") 'Fresh installation failed.'
    Assert (-not $first.BackupPath) 'Fresh installation unexpectedly made a backup.'
    Set-Content "$($first.Destination)/obsolete.txt" 'old file'
    Set-Content "$source/SKILL.md" "---`nname: maplessh-mcp`ndescription: Test fixture`n---`nVersion two"
    $second = & $installer -SourcePath $source -SkillsRoot $skillsRoot
    Assert ((Get-Content "$($second.Destination)/SKILL.md" -Raw) -match 'Version two') 'Update did not replace content.'
    Assert (-not (Test-Path "$($second.Destination)/obsolete.txt")) 'Update retained an obsolete file.'
    Assert (Test-Path "$($second.BackupPath)/obsolete.txt") 'Backup did not preserve old content.'
    Assert ((Get-Content "$($second.BackupPath)/SKILL.md" -Raw) -match 'Version one') 'Backup content changed.'
    $before = (Get-FileHash "$($second.Destination)/SKILL.md").Hash
    Remove-Item -LiteralPath "$source/scripts/Invoke-MapleSshMcp.ps1"
    $rejected = $false
    try { & $installer -SourcePath $source -SkillsRoot $skillsRoot | Out-Null } catch { $rejected = $true }
    Assert $rejected 'Incomplete skill was accepted.'
    Assert ((Get-FileHash "$($second.Destination)/SKILL.md").Hash -eq $before) 'Failed update changed the installed skill.'
    Assert (@(Get-ChildItem $skillsRoot -Force -Directory).Count -eq 1) 'Staging directory leaked into skills discovery.'
    Write-Output 'PASS: WhatIf, fresh install, update, backup, obsolete-file removal, invalid-source preservation, staging cleanup.'
} finally {
    $tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\', '/') + [IO.Path]::DirectorySeparatorChar
    if ([IO.Path]::GetFullPath($sandbox).StartsWith($tempRoot, [StringComparison]::OrdinalIgnoreCase) -and (Test-Path -LiteralPath $sandbox)) {
        Remove-Item -LiteralPath $sandbox -Recurse -Force
    }
}
