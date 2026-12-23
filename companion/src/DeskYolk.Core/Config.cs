using System.Globalization;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace DeskYolk.Core;

/// <summary>A launcher button: a name, an exe path or URI, and optional arguments.</summary>
/// <param name="IconPath">Optional image (.png, .ico, .exe) to use instead of the icon found for Target.</param>
public sealed record AppEntry(string Name, string Target, string? Args, string? IconPath = null);

/// <summary>A printer on the board's Printers page.</summary>
public sealed class PrinterEntry
{
    public const string Klipper = "klipper", Bambu = "bambu", OctoPrint = "octoprint";

    /// <summary>Stable id; the secret store keys Klipper API keys by it.</summary>
    public Guid Id { get; set; } = Guid.NewGuid();
    /// <summary><see cref="Klipper"/>, <see cref="Bambu"/> or <see cref="OctoPrint"/> (not supported yet).</summary>
    public string Kind { get; set; } = Klipper;
    public string Name { get; set; } = "";
    /// <summary>Klipper: Moonraker's address.</summary>
    public string? Url { get; set; }
    /// <summary>Bambu: the serial of a printer on the signed-in account.</summary>
    public string? Serial { get; set; }
    /// <summary>Klipper: optional Moonraker API key. Kept out of config.json; the app persists it in its secret store.</summary>
    [JsonIgnore] public string? Key { get; set; }

    public PrinterEntry Clone() => (PrinterEntry)MemberwiseClone();
}

/// <summary>
/// Companion settings, stored as JSON. Holds no secrets: the Bambu tokens, the Moonraker key and the
/// pairing key live in their own DPAPI-protected files.
/// </summary>
public sealed class Config
{
    public const int MaxApps = 6;
    public const int MaxPrinters = 6;
    /// <summary>The board keeps names up to 23 bytes.</summary>
    public const int MaxPrinterName = 23;

    public static string DefaultPath => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "DeskYolk", "config.json");

    public List<AppEntry> Apps { get; set; } = DefaultApps();
    /// <summary>Host or host:port used when deskyolk.local does not resolve.</summary>
    public string? ManualAddress { get; set; }
    /// <summary>Up to <see cref="MaxPrinters"/>, in the board's order.</summary>
    public List<PrinterEntry> Printers { get; set; } = [];
    /// <summary>Bambu Lab account region: "global" or "china".</summary>
    public string BambuRegion { get; set; } = "global";
    /// <summary>Before 0.4: the one Klipper printer. Read once and moved into <see cref="Printers"/>.</summary>
    [JsonIgnore(Condition = JsonIgnoreCondition.WhenWritingNull)] public string? MoonrakerUrl { get; set; }
    /// <summary>Before 0.4: the one Bambu printer. Read once and moved into <see cref="Printers"/>.</summary>
    [JsonIgnore(Condition = JsonIgnoreCondition.WhenWritingNull)] public string? BambuSerial { get; set; }
    /// <summary>Load moved pre-0.4 printer settings into <see cref="Printers"/>: save soon so the new ids stick.</summary>
    [JsonIgnore] public bool Migrated { get; private set; }
    /// <summary>Board backlight, 0–255.</summary>
    public byte Brightness { get; set; } = 200;
    /// <summary>Seconds without touch before the board dims; 0 = never.</summary>
    public ushort IdleDimS { get; set; } = 300;
    /// <summary>City for the board's weather, e.g. "Springfield" or "London, CA"; empty = no weather.</summary>
    public string City { get; set; } = "";
    public bool Fahrenheit { get; set; } = !RegionInfo.CurrentRegion.IsMetric;
    /// <summary>The three quick actions on the board's Home page, from <see cref="PcActions"/>.</summary>
    public List<string> HomeActions { get; set; } = DefaultHomeActions();
    /// <summary>The user said No to installing the PawnIO sensor driver: don't ask again at start (Settings still offers it).</summary>
    public bool PawnIoDeclined { get; set; }

    /// <summary>Actions the board can show on Home, with their names in Settings.</summary>
    public static readonly IReadOnlyList<(string Id, string Label)> PcActions =
    [
        ("mic", "Mic mute"), ("mute", "Speaker mute"), ("output", "Switch output"),
        ("lock", "Lock PC"), ("sleep", "Sleep PC"), ("screenshot", "Screenshot"),
    ];

    static List<string> DefaultHomeActions() => ["mic", "output", "lock"];

    static List<AppEntry> DefaultApps() =>
    [
        new("Spotify", "spotify:", null),
        new("WhatsApp", "whatsapp:", null),
        new("Gmail", "https://mail.google.com/", null),
    ];

    static readonly JsonSerializerOptions Json = new() { WriteIndented = true };

    /// <summary>Reads settings; a missing or unreadable file gives the defaults.</summary>
    public static Config Load(string path)
    {
        Config? c = null;
        try
        {
            if (File.Exists(path)) c = JsonSerializer.Deserialize<Config>(File.ReadAllText(path), Json);
        }
        catch (Exception e) when (e is JsonException or IOException or UnauthorizedAccessException) { }
        c ??= new Config();
        var home = c.HomeActions ?? [];
        if (home.Count != 3 || home.Distinct().Count() != 3 || home.Any(h => !PcActions.Any(a => a.Id == h)))
            c.HomeActions = DefaultHomeActions();
        c.City ??= "";
        c.Apps = (c.Apps ?? []).Where(a => a is not null && !string.IsNullOrWhiteSpace(a.Target)).Take(MaxApps).ToList();
        c.Printers = (c.Printers ?? []).Where(p => p is not null && !string.IsNullOrWhiteSpace(p.Kind)).Take(MaxPrinters).ToList();
        foreach (var p in c.Printers)
        {
            if (p.Id == Guid.Empty) p.Id = Guid.NewGuid();
            p.Name ??= "";
        }
        c.MigrateLegacyPrinters();
        return c;
    }

    /// <summary>Moves the pre-0.4 single Klipper URL and Bambu serial into <see cref="Printers"/>.</summary>
    void MigrateLegacyPrinters()
    {
        if (Printers.Count == 0 && (!string.IsNullOrWhiteSpace(MoonrakerUrl) || !string.IsNullOrWhiteSpace(BambuSerial)))
        {
            Migrated = true;
            if (!string.IsNullOrWhiteSpace(MoonrakerUrl))
                Printers.Add(new PrinterEntry { Kind = PrinterEntry.Klipper, Name = "Klipper", Url = MoonrakerUrl.Trim() });
            if (!string.IsNullOrWhiteSpace(BambuSerial))
                Printers.Add(new PrinterEntry { Kind = PrinterEntry.Bambu, Name = "Bambu", Serial = BambuSerial.Trim() });
        }
        MoonrakerUrl = null;
        BambuSerial = null;
    }

    /// <summary>Writes settings atomically (temp file, then replace).</summary>
    public void Save(string path)
    {
        if (Apps.Count > MaxApps) Apps = Apps.Take(MaxApps).ToList();
        if (Printers.Count > MaxPrinters) Printers = Printers.Take(MaxPrinters).ToList();
        Directory.CreateDirectory(Path.GetDirectoryName(Path.GetFullPath(path))!);
        var tmp = path + ".tmp";
        File.WriteAllText(tmp, JsonSerializer.Serialize(this, Json));
        File.Move(tmp, path, overwrite: true);
    }
}
