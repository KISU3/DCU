param(
    [Parameter(Mandatory = $true)]
    [string]$HostName,

    [Parameter(Mandatory = $true)]
    [string]$Port
)

$ErrorActionPreference = 'Stop'
$client = $null
$stream = $null

try {
    $portNumber = 0
    if (-not [int]::TryParse($Port, [ref]$portNumber) -or $portNumber -lt 1 -or $portNumber -gt 65535) {
        throw "Invalid TCP port: $Port"
    }

    Write-Host ("[INFO] Connecting to {0}:{1} ..." -f $HostName, $portNumber)
    $client = [System.Net.Sockets.TcpClient]::new()
    $client.ReceiveTimeout = 5000
    $client.SendTimeout = 5000
    $client.Connect($HostName, $portNumber)

    $stream = $client.GetStream()
    $command = [byte[]](0x30) # ASCII character '0'
    $stream.Write($command, 0, 1)
    $stream.Flush()

    # diagd requires EOF after the one-byte command.
    $client.Client.Shutdown([System.Net.Sockets.SocketShutdown]::Send)

    $buffer = New-Object byte[] 256
    $response = New-Object System.IO.MemoryStream
    while (($count = $stream.Read($buffer, 0, $buffer.Length)) -gt 0) {
        $response.Write($buffer, 0, $count)
        if ($response.Length -gt 1024) {
            throw 'Response exceeded the 1024-byte safety limit.'
        }
    }

    $reply = [System.Text.Encoding]::ASCII.GetString($response.ToArray()).Trim()
    Write-Host "[INFO] diagd response: $reply"

    switch ($reply) {
        'DRY-RUN' {
            Write-Host '[OK] Request accepted in dry-run mode. No reboot was performed.'
            exit 0
        }
        'REBOOTING' {
            Write-Warning 'diagd accepted the reboot request. The remote system may now restart.'
            exit 0
        }
        'INVALID' { throw 'diagd rejected the command format.' }
        'REJECTED' { throw 'diagd rejected the client or reboot request.' }
        default { throw "Unexpected or empty response from diagd: '$reply'" }
    }
}
catch {
    Write-Host "[ERROR] $($_.Exception.Message)" -ForegroundColor Red
    exit 1
}
finally {
    if ($stream) { $stream.Dispose() }
    if ($client) { $client.Dispose() }
}
