# MapleSSH MCP 技能

`maplessh-mcp/` 是随 MapleSSH 仓库维护的 Codex 技能，包含 MCP 调试、已保存 SSH 会话、远程命令及 SFTP 文件工具的操作说明和 PowerShell 调用脚本。需要先在 MapleSSH 的“视图 → MCP 服务”中开启服务。

## 从本地仓库安装

在仓库根目录运行（Windows PowerShell 5.1 或 PowerShell 7）：

```powershell
& ./skills/maplessh-mcp/scripts/Install-MapleSshSkill.ps1 -SourcePath ./skills/maplessh-mcp
```

默认安装到 `$env:CODEX_HOME/skills/maplessh-mcp`，未设置 `CODEX_HOME` 时使用 `$HOME/.codex/skills/maplessh-mcp`。需要自定义位置时传 `-SkillsRoot 'D:/Codex/skills'`。

若 Windows PowerShell 的执行策略阻止脚本，可用 `pwsh -NoProfile -File <脚本路径> <参数>`；也可在检查脚本后用 `powershell -NoProfile -ExecutionPolicy Bypass -File <脚本路径> <参数>` 仅对本次进程放行，无需更改系统执行策略。

## 首次通过 GitHub 安装

需要 Git。下载脚本后先检查内容，再运行；脚本从 GitHub 获取技能：

```powershell
$installer = Join-Path $env:TEMP 'Install-MapleSshSkill.ps1'
Invoke-WebRequest -UseBasicParsing -Uri 'https://raw.githubusercontent.com/fengzhanhuaer/MapleSSH/main/skills/maplessh-mcp/scripts/Install-MapleSshSkill.ps1' -OutFile $installer
Get-Content -LiteralPath $installer
& $installer
```

## 后续从 GitHub 更新

```powershell
$codexRoot = if ($env:CODEX_HOME) { $env:CODEX_HOME } else { Join-Path $HOME '.codex' }
& (Join-Path $codexRoot 'skills/maplessh-mcp/scripts/Install-MapleSshSkill.ps1')
```

默认从 `fengzhanhuaer/MapleSSH` 的 `main` 分支获取最新技能。可用 `-Ref <分支或标签>` 指定版本，或加 `-WhatIf` 预览目的地。更新是手动触发的，不会后台轮询 GitHub。

脚本先下载并校验必需文件，再暂存和替换整个技能目录，避免遗留已删除的旧文件。替换前将原技能完整移到 Codex 目录下的 `skill-backups/`，备份路径及来源提交号会显示在结果中；下载或校验失败时保留当前技能，替换失败时尝试恢复原目录。备份放在 `skills/` 外，避免被重复发现。安装来源记录在 `.maplessh-source.json` 中。

恢复旧版时，先将当前 `skills/maplessh-mcp` 改名并移到 `skills/` 外，再把结果中的备份目录移回 `skills/maplessh-mcp`。更新会替换本地对技能的修改，旧内容保留在备份里。

安装或更新完成后，重启 Codex／打开新会话以重新加载技能。这只更新技能，不更新 MapleSSH EXE，也不修改全局 `AGENTS.md`、MCP 设置或 SSH 配置。技能内仍保留原有的主机指纹核验和每次文件传输批准要求。

## 维护与验证

修改仓库中的 `skills/maplessh-mcp`，提交并推送到 GitHub 后，其他机器可执行上述更新命令同步。

```powershell
pwsh -NoProfile -File ./skills/tests/Test-MapleSshSkill.ps1
```

测试使用临时目录，验证安装、更新、备份、失败保护与预览，不访问真实 SSH 主机或用户技能目录。
