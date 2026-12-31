# Sends spwiitify.zip to the Homebrew Channel over the home network, the same
# way the Open Shop Channel Downloader's "Send to Wii" button does.
param(
	[string]$Address,
	[string]$Package = (Join-Path $PSScriptRoot 'spwiitify.zip')
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression

# The Homebrew Channel wants the app's own folder at the top of the zip, not "apps".
function Convert-Package([byte[]]$Bytes) {
	$source = New-Object System.IO.Compression.ZipArchive (New-Object System.IO.MemoryStream (, $Bytes))
	$output = New-Object System.IO.MemoryStream
	$target = New-Object System.IO.Compression.ZipArchive ($output, [System.IO.Compression.ZipArchiveMode]::Create, $true)
	foreach ($entry in $source.Entries) {
		if ($entry.FullName -notlike 'apps/*' -or $entry.Length -eq 0) { continue }
		$from = $entry.Open()
		$to = $target.CreateEntry($entry.FullName.Substring(5)).Open()
		$from.CopyTo($to)
		$to.Dispose()
		$from.Dispose()
	}
	$target.Dispose()
	$source.Dispose()
	return , $output.ToArray()
}

function Get-BigEndian([uint32]$Value) {
	$bytes = [BitConverter]::GetBytes($Value)
	[Array]::Reverse($bytes)
	return , $bytes
}

$client = New-Object System.Net.Sockets.TcpClient
try {
	if (-not (Test-Path -LiteralPath $Package)) { throw "Can't find $Package." }
	$data = Convert-Package ([System.IO.File]::ReadAllBytes((Resolve-Path -LiteralPath $Package).ProviderPath))

	if (-not $Address) {
		Write-Host 'On the Wii, open the Homebrew Channel and press HOME. The IP address is at the top.'
		Write-Host 'Then press HOME again, so that the list of apps is showing.'
		$Address = Read-Host "Type the Wii's IP address"
	}
	$ip = $null
	if (-not [System.Net.IPAddress]::TryParse($Address.Trim(), [ref]$ip)) { throw "'$Address' isn't an IP address. It looks like 192.168.1.50." }

	Write-Host "Connecting to $ip..."
	if (-not $client.ConnectAsync($ip, 4299).Wait(5000)) { throw 'The Wii did not answer.' }
	$client.SendTimeout = 30000
	$stream = $client.GetStream()

	# Header: "HAXX", version 0.5, length of the name, size sent, size unpacked.
	# Equal sizes tell the Homebrew Channel that the data isn't compressed again.
	$name = [System.Text.Encoding]::ASCII.GetBytes("spwiitify.zip`0")
	$size = Get-BigEndian $data.Length
	[byte[]]$header = [System.Text.Encoding]::ASCII.GetBytes('HAXX') + [byte[]](0, 5, 0, $name.Length) + $size + $size
	$stream.Write($header, 0, $header.Length)
	for ($at = 0; $at -lt $data.Length; $at += 4096) {
		$stream.Write($data, $at, [Math]::Min(4096, $data.Length - $at))
	}
	$stream.Write($name, 0, $name.Length)
	# Wait for the Wii to close its end, so nothing still on its way is cut off.
	try {
		$client.Client.Shutdown([System.Net.Sockets.SocketShutdown]::Send)
		$stream.ReadTimeout = 60000
		$null = $stream.ReadByte()
		Write-Host 'Sent. On the Wii, choose Yes to extract it, then open Spwiitify.'
	} catch {
		Write-Host "Sent, but the Wii didn't confirm it. Look at the Wii: if it asks to extract the file, choose Yes. If not, try again."
	}
} catch {
	$problem = $_.Exception
	while ($problem.InnerException) { $problem = $problem.InnerException }
	Write-Host "Not sent: $($problem.Message)"
	Write-Host 'Check that the Homebrew Channel is showing its list of apps, with no menu open, that the IP address is right, and that both are on the same network.'
	exit 1
} finally {
	$client.Dispose()
}
