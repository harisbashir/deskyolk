namespace DeskYolk.Protocol;

// Protocol v1 (docs/protocol.md). Records mirror the firmware parser in
// firmware/lib/core/protocol.{h,cpp}; change both together.

public static class ProtocolInfo
{
    public const int Version = 1;
}

// ---- companion → board -------------------------------------------------------

public sealed record PcStats(float CpuLoad, float? CpuTemp, float GpuLoad, float? GpuTemp,
    uint RamUsedMb, uint RamTotalMb, uint VramUsedMb, uint VramTotalMb, string GpuName)
{
    /// <summary>Fan speeds in RPM; null when the PC doesn't report one (0 is a stopped fan).</summary>
    public float? CpuFanRpm { get; init; }
    public float? GpuFanRpm { get; init; }
}

public sealed record MediaInfo(string Title, string Artist, string App, bool Playing,
    int PositionS, int DurationS, byte Volume, uint ArtId)
{
    public static readonly MediaInfo Nothing = new("", "", "", false, 0, 0, 0, 0);
}

public sealed record AppSlot(byte Slot, string Name, uint IconId);

public sealed record AppsMessage(IReadOnlyList<AppSlot> Apps);

/// <summary>A printer slot on the board. Kind is klipper, bambu or octoprint; Url and Key are Klipper's.</summary>
public sealed record BoardPrinter(string Kind, string Name, string? Url = null, string? Key = null);

/// <summary>
/// Board settings. Printers null leaves the board's list alone; it is also sent as the pre-0.4 "moonraker"
/// group (its first Klipper printer) so an older board keeps working until it updates.
/// </summary>
public sealed record BoardConfig(IReadOnlyList<BoardPrinter>? Printers, byte? Brightness, ushort? IdleDimS);

public enum BambuPhase { NotSetUp, Offline, Idle, Preparing, Printing, Paused, Finished, Failed }

/// <summary>A Bambu printer as the board shows it. Color is 0xFFRRGGBB of the loaded spool, 0 for none.</summary>
public sealed record BambuStatus(BambuPhase Phase, string File, int Pct, int RemainMin, int Layer, int Layers,
    float Nozzle, float NozzleTarget, float Bed, float BedTarget, uint Color, string Error, bool TokenExpired)
{
    public static readonly BambuStatus NotSetUp = new(BambuPhase.NotSetUp, "", 0, 0, 0, 0, 0, 0, 0, 0, 0, "", false);

    /// <summary>The board's printer slot this is for; null means its first Bambu printer.</summary>
    public int? Slot { get; init; }
}

/// <summary>Current weather. Kind is one of clear, partly, cloudy, fog, drizzle, rain, snow, storm.</summary>
public sealed record Weather(float Temp, float Hi, float Lo, string Kind, bool Day, string Place);

/// <summary>Wall clock for the board: unix time, the PC's UTC offset, 12/24 h, and weather when a city is set.</summary>
public sealed record EnvMessage(long Now, int UtcOffsetS, bool H24, Weather? Wx, int WxAgeS = 0);

/// <summary>
/// PC controls shown on the board. MicMuted is null when there is no microphone; Mac (AA:BB:..) is for
/// Wake-on-LAN; Home names the three Home-page actions (mic, mute, output, lock, sleep, screenshot).
/// </summary>
public sealed record PcCtlMessage(bool? MicMuted, bool Muted, string Out, string? Mac, IReadOnlyList<string> Home);

public sealed record ClientHello(string Client, string Ver);
public sealed record AuthRequest(string Mac);
public sealed record PairRequest(string Client);
public sealed record PairConfirm(string Nonce, string Mac);
public sealed record OtaBegin(uint Size, string Sha256);
public sealed record OtaEnd;

// ---- board → companion -------------------------------------------------------

public sealed record Command(string Cmd, int? Slot, int? Value);

public abstract record IncomingMessage;
public sealed record HelloMessage(string Nonce, int Version, string Fw, bool Paired) : IncomingMessage;
public sealed record AuthOkMessage : IncomingMessage;
public sealed record PairedMessage : IncomingMessage;
public sealed record PairCodeMessage(int Digits, int ExpiresS) : IncomingMessage;
public sealed record CmdMessage(Command Command) : IncomingMessage;
public sealed record StateMessage(string Fw, int Rssi, uint UptimeS, uint Heap) : IncomingMessage;
public sealed record OtaProgressMessage(int Pct) : IncomingMessage;
public sealed record OtaDoneMessage : IncomingMessage;
public sealed record ErrorMessage(string Code) : IncomingMessage;
public sealed record UnknownMessage(string? Type) : IncomingMessage;
