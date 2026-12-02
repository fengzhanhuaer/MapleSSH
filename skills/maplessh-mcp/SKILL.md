---
name: maplessh-mcp
description: Use when accessing remote machines over SSH, connecting saved sessions, running remote commands, browsing remote directories, uploading or downloading files with SFTP, or performing server diagnostics and deployment over SSH.
---

# MapleSSH MCP

## Install And Update

The maintained source is `skills/maplessh-mcp` in https://github.com/fengzhanhuaer/MapleSSH.
When the user requests a skill update, run the installed `scripts/Install-MapleSshSkill.ps1` to fetch `main` from GitHub (requires Git). It also accepts `-Ref <branch-or-tag>`, `-WhatIf`, and `-SkillsRoot <directory>`. Use `-SourcePath <skill-directory>` only for an explicit local installation. The installer preserves the previous skill outside the discovery directory in `skill-backups`, reports the source commit and backup path, and records provenance in `.maplessh-source.json`. Restart Codex or open a new session after updating. This updates only the skill, not the MapleSSH application or global instructions.

## Default Transport

Use MapleSSH MCP for the user's SSH tasks across workspaces. Do not silently fall back to OpenSSH, plink, Paramiko, direct libssh2, or another SSH transport. An explicit user choice of another transport takes precedence.

Prefer native MapleSSH MCP tools when exposed. Otherwise use the bundled PowerShell helper to send JSON-RPC to http://127.0.0.1:18542/mcp. This is still MapleSSH MCP, not a separate SSH client. Never read or decrypt saved passwords, private keys, or MapleSSH's vault to connect.

## Discover And Connect

1. Initialize MCP, send notifications/initialized, and discover tools/list. Live tool schemas are authoritative.
2. Call list_sessions to get current IDs, names, hosts, ports, and states. Do not hardcode IDs or select targets from old memory.
3. Match the requested name or host. Ask when targets are ambiguous. For an unspecified connectivity-only test, prefer an existing connection; otherwise identify the selected saved session before connecting. This does not authorize changes on an arbitrary server.
4. Call get_session_status. Reuse existing connections. If disconnected, call connect_session, then check status with a bounded deadline, normally 30 seconds. started=true is not proof of login.
5. If unavailable, ask the user to open MapleSSH and enable View / MCP Service. Pending host-key confirmation requires the user to verify the fingerprint in the GUI; never auto-trust or replace keys. Missing sessions should be configured through MapleSSH.

## Execute And Verify

- Read terminal output first. This is a shared interactive terminal, not an isolated exec channel. Do not type shell commands into an editor, password prompt, database console, or foreground process. If unclear, ask instead of sending Ctrl+C.
- send_terminal_input takes session_id and raw text. Append a carriage return ([char]13 in PowerShell) to submit a command; the tool does not append Enter.
- Keep within the requested scope. Connectivity checks use small read-only probes such as hostname, whoami, or uname -sr, not remote file, service, package, or firewall changes.
- accepted=true only confirms queued input. Use a unique marker and read actual output. After stripping ANSI escapes, match the marker on a standalone line: its presence inside echoed command text does not prove execution.
- When a POSIX-shell exit code is needed, append a unique marker printed with the immediately captured $? in the same shell input. This does not work unchanged in other shells, foreground programs, or commands that exit/replace the shell.
- read_terminal_output returns a recent snapshot, not a cursor. max_bytes ranges from 1 to 1048576, default 65536. Snapshots overlap and can truncate; do not concatenate blindly. Poll within a deadline and report unknown completion honestly.
- Never automatically resend input after a timeout, lost reply, or missing marker: the remote action may already have happened. Inspect status/output before retrying.
- Disconnect connections created only for verification afterward. Preserve pre-existing connections unless asked otherwise. Disconnection may leave the GUI tab open; report actual cleanup state.

## File Browsing And Transfers

Discover these tools in tools/list before using them. If they are missing, explain that the running MapleSSH version lacks file tools and ask the user to switch to a compatible build and enable MCP; do not stop their running application or silently use another transport.

| Tool | Arguments | Result |
| --- | --- | --- |
| list_directory | session_id, path (optional, defaults to .) | Async job_id; query get_file_job for entries |
| upload_file | session_id, local_path, remote_path, overwrite (optional, default false) | Async job_id; requires GUI approval |
| download_file | session_id, local_path, remote_path, overwrite (optional, default false) | Async job_id; requires GUI approval |
| get_file_job | job_id | state, progress, error or directory entries |
| cancel_file_job | job_id | Actual state after requesting cancellation |

- Resolve the target from the live session list, verify it is connected, and confirm the requested source and destination. Transfer paths must be absolute: local Windows file path and remote POSIX path. Never guess a destination or enable overwrite unless authorized. Inspect directory entries when needed; directory results can be truncated.
- These tools use MapleSSH's internal SFTP, not external SCP. The first version transfers one regular file at a time, not recursive directories, file symlinks or special files. Each connected session allows one file job at a time, shared with the GUI browser. Do not cancel another user's job to make room.
- Save the returned job_id. awaiting_approval means the user must review the host, both paths and overwrite choice in MapleSSH's approval window. Report that it is waiting and hand control to the user; never approve on their behalf, resubmit to generate another prompt, or bypass approval by sending file contents through the terminal.
- Poll get_file_job within a deadline appropriate to the task. Only state=succeeded confirms completion; running and awaiting_approval are not success. failed and cancelled are terminal states; report error and any uncertainty. HTTP success or a returned job_id is not transfer success. A tool result can have isError=false while the asynchronous job itself has failed.
- On timeout or a lost submission reply, inspect existing state and ask when job_id is unknown; do not automatically submit another upload/download. cancel_file_job is a request, not rollback: query the job afterward. If commit was interrupted, the destination may already have changed; inspect before retrying. Connection close/reconnect cancels its jobs, and old approvals cannot authorize a new connection.
- Directory browsing is independent of the shared shell's working directory. path=. is the SFTP starting directory, not proof of the shell's pwd. The GUI supports a parent entry (..), right-click upload/download, and a deliberate “cd 跳转” action that sends POSIX cd directly without a confirmation dialog; there is no dedicated MCP cd tool. If a shell directory change is requested, first check the terminal context, quote the path safely, then verify actual output as for any other command. Do not send cd merely to browse files. Removing the cd prompt does not remove per-transfer local-file approval or overwrite protection.
- Closing MCP cancels unfinished MCP file jobs. Task IDs expire (recent 32 backend jobs per connection, up to 64 MCP indexes); an expired ID does not prove that an operation failed. File contents, paths and task state are not part of configuration backups. MCP is loopback-only and currently has no access token; never expose it through a proxy to another machine.

## PowerShell Helper

~~~powershell
$skillRoot = if ($env:CODEX_HOME) { Join-Path $env:CODEX_HOME 'skills\maplessh-mcp' } else { Join-Path $HOME '.codex\skills\maplessh-mcp' }
$mcp = Join-Path $skillRoot 'scripts\Invoke-MapleSshMcp.ps1'
& $mcp -Method initialize
& $mcp -Method notifications/initialized
& $mcp -Method tools/list
$sessions = & $mcp -Tool list_sessions
$sessions.structuredContent
~~~

Serialize arguments instead of constructing JSON by concatenation. Resolve $selectedSessionId from the live session list:

~~~powershell
$arguments = @{ session_id = $selectedSessionId } | ConvertTo-Json -Compress
& $mcp -Tool get_session_status -ArgumentsJson $arguments
$arguments = @{ session_id = $selectedSessionId; max_bytes = 8192 } | ConvertTo-Json -Compress
& $mcp -Tool read_terminal_output -ArgumentsJson $arguments
~~~

After confirming a POSIX shell prompt, a read-only round trip can use:

~~~powershell
$marker = 'MAPLESSH_PROBE_' + [guid]::NewGuid().ToString('N')
$command = "printf '\n%s\n' '$marker'; hostname; whoami; uname -sr" + [char]13
$arguments = @{ session_id = $selectedSessionId; text = $command } | ConvertTo-Json -Compress
& $mcp -Tool send_terminal_input -ArgumentsJson $arguments
~~~

The helper returns the MCP result object with structuredContent and throws on HTTP, JSON-RPC, or tool errors. It never selects a host, opens a connection, or retries by itself. Report target, input submitted, actual output/exit evidence, and uncertainty separately.

For file operations, use the same helper; no separate SCP client is needed. After resolving $selectedSessionId from live discovery, submit a directory listing and query its job (repeat only the query within a bounded deadline if still running):

~~~powershell
$arguments = @{ session_id = $selectedSessionId; path = '/' } | ConvertTo-Json -Compress
$submission = & $mcp -Tool list_directory -ArgumentsJson $arguments
$jobId = $submission.structuredContent.job_id
$arguments = @{ job_id = $jobId } | ConvertTo-Json -Compress
$status = & $mcp -Tool get_file_job -ArgumentsJson $arguments
$status.structuredContent
~~~

For upload_file or download_file, serialize session_id, the user-approved local_path and remote_path, and overwrite=false unless explicitly authorized. Keep job_id even while awaiting_approval, then use get_file_job; inspect state and error inside structuredContent rather than relying on the helper not throwing.
