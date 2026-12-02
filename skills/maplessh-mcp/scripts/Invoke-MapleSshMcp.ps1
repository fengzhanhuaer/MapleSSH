[CmdletBinding()]
param(
    [ValidateSet('initialize', 'notifications/initialized', 'tools/list', 'tools/call', 'ping')]
    [string]$Method = 'tools/call',

    [string]$Tool,

    [string]$ArgumentsJson = '{}',

    [ValidateRange(1, 120)]
    [int]$TimeoutSec = 15
)

$ErrorActionPreference = 'Stop'
$parameters = @{}

if ($Method -eq 'tools/call') {
    if ([string]::IsNullOrWhiteSpace($Tool)) {
        throw 'A tool name is required for tools/call.'
    }
    $arguments = ConvertFrom-Json -InputObject $ArgumentsJson -ErrorAction Stop
    if ($null -eq $arguments -or $arguments -isnot [pscustomobject]) {
        throw 'ArgumentsJson must contain a JSON object.'
    }
    $parameters = @{ name = $Tool; arguments = $arguments }
} elseif ($Tool -or $ArgumentsJson -ne '{}') {
    throw 'Tool and ArgumentsJson are only supported for tools/call.'
} elseif ($Method -eq 'initialize') {
    $parameters = @{
        protocolVersion = '2025-11-25'
        capabilities = @{}
        clientInfo = @{ name = 'codex-maplessh-mcp'; version = '1.0.0' }
    }
}

$request = @{ jsonrpc = '2.0'; method = $Method; params = $parameters }
if ($Method -ne 'notifications/initialized') {
    $request.id = [guid]::NewGuid().ToString('N')
}
$body = ConvertTo-Json -InputObject $request -Depth 20 -Compress
$headers = @{ Accept = 'application/json, text/event-stream' }
if ($Method -ne 'initialize') {
    $headers['MCP-Protocol-Version'] = '2025-11-25'
}

try {
    $response = Invoke-RestMethod -Uri 'http://127.0.0.1:18542/mcp' -Method Post -ContentType 'application/json; charset=utf-8' -Headers $headers -Body ([Text.Encoding]::UTF8.GetBytes($body)) -TimeoutSec $TimeoutSec -ErrorAction Stop
} catch {
    throw "MapleSSH MCP request failed: $($_.Exception.Message) No automatic retry was attempted; terminal input or a file job may already have been accepted. Inspect existing state before resubmitting."
}

if ($Method -eq 'notifications/initialized') {
    return
}
if ($null -eq $response -or $response.jsonrpc -ne '2.0' -or $response.id -ne $request.id) {
    throw 'Invalid or mismatched MapleSSH MCP response.'
}
if ($null -ne $response.error) {
    throw "MapleSSH MCP JSON-RPC error $($response.error.code): $($response.error.message)"
}
if ($null -eq $response.result) {
    throw 'MapleSSH MCP response has no result.'
}
if ($response.result.isError -eq $true) {
    $details = ($response.result.content | Where-Object { $_.type -eq 'text' } | ForEach-Object { $_.text }) -join [Environment]::NewLine
    throw "MapleSSH MCP tool error: $details"
}

$response.result
