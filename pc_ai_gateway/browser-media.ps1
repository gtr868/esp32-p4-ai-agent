param([ValidateSet('edge','chrome')]$Browser, [ValidateSet('prev','next','toggle','pause','resume')]$Action)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Runtime.WindowsRuntime
$managerType = [Windows.Media.Control.GlobalSystemMediaTransportControlsSessionManager,Windows.Media.Control,ContentType=WindowsRuntime]
$asTask = [System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object {
    $_.Name -eq 'AsTask' -and $_.IsGenericMethod -and $_.GetGenericArguments().Count -eq 1 -and
    $_.GetParameters().Count -eq 1 -and $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1'
} | Select-Object -First 1
function Wait-Operation($Operation, $Type) {
    $task = $asTask.MakeGenericMethod($Type).Invoke($null, @($Operation))
    $task.GetAwaiter().GetResult()
}
$manager = Wait-Operation ($managerType::RequestAsync()) $managerType
$pattern = if ($Browser -eq 'edge') { 'msedge|microsoftedge' } else { 'chrome|chromium' }
$sessions = @($manager.GetSessions() | Where-Object { $_.SourceAppUserModelId -match $pattern })
if ($sessions.Count -eq 0) { exit 2 }
if ($sessions.Count -gt 1) { exit 4 }
$s = $sessions[0]
$controls = $s.GetPlaybackInfo().Controls
switch ($Action) {
    'prev'   { if (!$controls.IsPreviousEnabled) { exit 3 }; $op = $s.TrySkipPreviousAsync() }
    'next'   { if (!$controls.IsNextEnabled) { exit 3 }; $op = $s.TrySkipNextAsync() }
    'toggle' { if (!$controls.IsPlayPauseToggleEnabled) { exit 3 }; $op = $s.TryTogglePlayPauseAsync() }
    'pause'  { if (!$controls.IsPauseEnabled) { exit 3 }; $op = $s.TryPauseAsync() }
    'resume' { if (!$controls.IsPlayEnabled) { exit 3 }; $op = $s.TryPlayAsync() }
}
if (!(Wait-Operation $op ([bool]))) { exit 3 }
