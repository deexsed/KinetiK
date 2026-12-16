# Run against an isolated test service with a signed Windows installation.
param([Parameter(Mandatory)][string]$Executable, [switch]$Terrasses, [switch]$Diagnostics,
      [switch]$Shop, [switch]$Inactive, [switch]$Measure, [switch]$Requeue, [switch]$Activate)
$ErrorActionPreference = "Stop"
if ($Measure -and ($Inactive -or $Terrasses -or !$Diagnostics)) {
    throw "Frame measurement requires the depot and explicit -Diagnostics"
}
Add-Type @'
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class LobbyTest {
    [DllImport("user32")] public static extern IntPtr GetDlgItem(IntPtr h, int id);
    [DllImport("user32", CharSet=CharSet.Unicode)] static extern IntPtr SendMessage(IntPtr h,int m,int w,StringBuilder text);
    [DllImport("user32", CharSet=CharSet.Unicode)] static extern IntPtr SendMessage(IntPtr h,int m,int w,string text);
    [DllImport("user32")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32")] public static extern bool SetForegroundWindow(IntPtr window);
    [DllImport("user32")] public static extern IntPtr GetLastActivePopup(IntPtr h);
    public static string Read(IntPtr h,int id) {
        var text = new StringBuilder(512);
        SendMessage(GetDlgItem(h,id),13,text.Capacity,text);
        return text.ToString();
    }
    public static void Set(IntPtr h,int id,string text) { SendMessage(GetDlgItem(h,id),12,0,text); }
    public static void Click(IntPtr h,int id) { SendMessage(GetDlgItem(h,id),245,0,""); }
    public static void Second(IntPtr h) { SendMessage(GetDlgItem(h,106),334,1,""); }
    [DllImport("user32")] public static extern bool PostMessage(IntPtr h,int msg,int w,int l);
}
'@
$process = Start-Process -FilePath (Resolve-Path $Executable).Path -PassThru
function Wait-Lobby([scriptblock]$Condition, [int]$Seconds=20) {
    $limit=[DateTime]::UtcNow.AddSeconds($Seconds)
    do {
        Start-Sleep -Milliseconds 250
        $process.Refresh()
        if ($process.HasExited) {throw "Client exited with $($process.ExitCode)"}
        if (& $Condition) {return}
    } while ([DateTime]::UtcNow -lt $limit)
    throw "Lobby timeout. $([LobbyTest]::Read($window,108))"
}
$window=0
try {
    Wait-Lobby { [LobbyTest]::GetDlgItem($process.MainWindowHandle,101) -ne 0 }
    $window=$process.MainWindowHandle
    $name="Пилот"+[guid]::NewGuid().ToString("N").Substring(0,8)
    [LobbyTest]::Set($window,101,$name)
    [LobbyTest]::Set($window,102,[guid]::NewGuid().ToString("N"))
    if ($Diagnostics) { [LobbyTest]::Click($window,109) }
    [LobbyTest]::Click($window,103)
    Wait-Lobby { [LobbyTest]::Read($window,105).StartsWith($name) }
    $before=[LobbyTest]::Read($window,105)
    Write-Output $before
    if ($Terrasses) { [LobbyTest]::Second($window) }
    [LobbyTest]::Click($window,107)
    Wait-Lobby { ![LobbyTest]::IsWindowVisible($window) } 90
    Write-Output "Match launched"
    $timer=[Diagnostics.Stopwatch]::StartNew()
    $timeout=if ($Measure) {410} else {120}
    $drive=@{button=0; scan=0; presses=0; focused=0; background=0}
    Wait-Lobby {
        if ([LobbyTest]::IsWindowVisible($window)) {return $true}
        $game=$process.MainWindowHandle
        if (!$Inactive -and $game -and $game -ne $window -and $process.MainWindowTitle.StartsWith("KinetiK - TDM")) {
            if ($Activate -and !$drive.focused -and !$drive.background) {
                [void][LobbyTest]::SetForegroundWindow($game)
            }
            if ([LobbyTest]::GetForegroundWindow() -ne $game) {
                # SDL clears held input on focus loss. Do not count synthetic
                # input ignored by the game or steal focus from another app.
                $drive.background++
                $drive.button=0
                return $false
            }
            $drive.focused++
            # Only the SDL window belonging to this test process receives input.
            if ($Measure) {
                if ($process.MainWindowTitle -notmatch '\(limit 1000\) \| (\d+):(\d\d)') {
                    throw "Unexpected benchmark rules"
                }
                $seconds=365-60*[int]$Matches[1]-[int]$Matches[2]
                if ($seconds -lt 62) {return $false}
                $forward=($seconds-62)%4 -lt 2
                $button=if ($forward) {87} else {83}
                if ($drive.button -ne $button) {
                    if ($drive.button) {
                        [void][LobbyTest]::PostMessage($game,257,$drive.button,0xC0000001 -bor $drive.scan)
                    }
                    $drive.button=$button
                    $drive.scan=if ($forward) {0x110000} else {0x1F0000}
                    [void][LobbyTest]::PostMessage($game,256,$drive.button,1 -bor $drive.scan)
                    $drive.presses++
                }
            }
            [void][LobbyTest]::PostMessage($game,256,32,0x390001)
            [void][LobbyTest]::PostMessage($game,257,32,0xC0390001)
        }
        return $false
    } $timeout
    if (!$Inactive) {
        Write-Output "TDM input samples in foreground $($drive.focused), background $($drive.background)"
        if (!$drive.focused) {throw "No foreground input reached the TDM window"}
    }
    if ($Measure) {
        Write-Output "Elapsed $($timer.Elapsed.TotalSeconds) s, direction changes $($drive.presses), peak RSS $($process.PeakWorkingSet64)"
        if ($timer.Elapsed.TotalSeconds -lt 360 -or $drive.presses -lt 145) {throw "Incomplete benchmark"}
    }
    Wait-Lobby { [LobbyTest]::Read($window,108).StartsWith("Матч завершён") }
    if ([LobbyTest]::Read($window,108).Contains("обрабатывается")) {
        Start-Sleep -Seconds 3
        [LobbyTest]::Click($window,115)
        Wait-Lobby { [LobbyTest]::Read($window,108).StartsWith("Матч завершён") }
    }
    $after=[LobbyTest]::Read($window,105)
    $result=[LobbyTest]::Read($window,108)
    Write-Output $after,$result
    if ($Inactive) {
        if ($after -ne $before -or !$result.Contains("не начисляется")) {throw "Unexpected inactive result"}
    } elseif (!$after.StartsWith($name) -or $after -notmatch '[1-9]\d* XP.*[1-9]\d* Credits' -or !$result.Contains("+")) {
        throw "Missing match reward"
    }
    if ($Requeue) {
        [LobbyTest]::Click($window,107)
        $cancel=[LobbyTest]::GetDlgItem($window,114)
        # The cancel button is visible even before the server issues a ticket.
        Wait-Lobby { [LobbyTest]::Read($window,108).StartsWith("Ищем игроков") }
        if (![LobbyTest]::IsWindowVisible($cancel)) {throw "Cannot cancel the new ticket"}
        [LobbyTest]::Click($window,114)
        Wait-Lobby { [LobbyTest]::Read($window,108) -eq "Поиск отменён." }
        if ([LobbyTest]::Read($window,105) -ne $after) {throw "Search changed the account"}
        Write-Output "Post-match search and cancellation verified"
    }
    if ($Shop) {
        if (![LobbyTest]::Read($window,117).Contains("100 Credits")) {throw "Unexpected price"}
        [void][LobbyTest]::PostMessage($window,273,117,0)
        Wait-Lobby { [LobbyTest]::GetLastActivePopup($window) -ne $window }
        $popup=[LobbyTest]::GetLastActivePopup($window)
        [LobbyTest]::Click($popup,6)
        Wait-Lobby { [LobbyTest]::Read($window,117).StartsWith("Применить") }
        $balance=[LobbyTest]::Read($window,105)
        if ([int]($after.Split(" ")[-2]) - [int]($balance.Split(" ")[-2]) -ne 100) {throw "Wrong debit"}
        foreach ($label in "Снять","Применить") {
            [LobbyTest]::Click($window,117)
            Wait-Lobby { [LobbyTest]::Read($window,117).StartsWith($label) }
            if ([LobbyTest]::Read($window,105) -ne $balance) {throw "Equip changed balance"}
        }
        Write-Output "Purchase, equip and removal verified"
    }
} finally {
    if ($window) { [void][LobbyTest]::PostMessage($window,16,0,0) }
    if (!$process.WaitForExit(12000)) { $process.Kill() }
    $process.Dispose()
}
