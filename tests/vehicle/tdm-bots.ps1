#Requires -Version 7.3

# Called from Invoke-NetworkSession after the local server starts listening.
# The ordered map manifest also contains scenery, so seat IDs need not be contiguous.
function Start-TdmBots([string[]] $Content = @(), [ValidateSet(2, 4)] [int] $ExpectedSeats = 2) {
    $executable = (Resolve-Path -LiteralPath (Join-Path $BuildDirectory 'game/bots/kinetik-bot.exe')).Path
    $report = Read-NetworkLog (Join-Path $logs 'server.out')
    $vehicles = [regex]::Matches($report, '(?m)^vehicle_id=([1-9][0-9]*) uuid=([0-9a-f-]{36}) ')
    if ($vehicles.Count -ne $ExpectedSeats) {
        throw "Expected $ExpectedSeats assigned vehicles in the local TDM match"
    }
    $summary.BotSha256 = (Get-FileHash -LiteralPath $executable -Algorithm SHA256).Hash
    $summary.BotSeats = [ordered]@{}
    foreach ($vehicle in $vehicles) {
        $seat = $vehicle.Groups[1].Value
        $summary.BotSeats[$seat] = $vehicle.Groups[2].Value
        Start-SessionChild "bot-$seat" $executable (@($clientPackage, $endpoint, $seat) + $Content)
    }
}
