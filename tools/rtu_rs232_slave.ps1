[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [ValidatePattern('^COM[1-9][0-9]*$')]
    [string]$Port,

    [ValidateRange(1, 2147483647)]
    [int]$Count = 2,

    [ValidateRange(1, 2147483647)]
    [int]$TimeoutMs = 120000
)

# Unit 1, function 03, start address 0, 2 registers, then CRC.
$expected = '01-03-00-00-00-02-C4-0B'
# Register words FF85 and 025C represent -12.3 C and 60.4% RH at scale 0.1.
[byte[]]$response = 0x01, 0x03, 0x04, 0xFF, 0x85, 0x02, 0x5C, 0xDA, 0x97
$serial = [System.IO.Ports.SerialPort]::new($Port, 9600, 'None', 8, 'One')
$serial.ReadTimeout = $TimeoutMs
$serial.WriteTimeout = $TimeoutMs

try {
    $serial.Open()
    Write-Host "Listening on $Port at 9600 8N1 for $Count request(s)"
    for ($frame = 1; $frame -le $Count; $frame++) {
        $request = [byte[]]::new(8)
        for ($i = 0; $i -lt $request.Length; $i++) {
            $request[$i] = $serial.ReadByte()
        }
        $received = [BitConverter]::ToString($request)
        Write-Host "RX #$frame $received"
        if ($received -ne $expected) {
            throw "Unexpected request. Expected $expected; received $received."
        }
        $serial.Write($response, 0, $response.Length)
        Write-Host "TX #$frame $([BitConverter]::ToString($response))"
    }
}
finally {
    $serial.Dispose()
}
