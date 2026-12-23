using DeskYolk.Core.Bambu;
using DeskYolk.Core;
using DeskYolk.Protocol;

namespace DeskYolk.Core.Tests;

sealed class FakeLauncher : ILauncher
{
    public List<AppEntry> Launched { get; } = new();
    public LaunchResult Result { get; set; } = LaunchResult.Ok;
    public Func<AppEntry, byte[]?> Icon { get; set; } = a => Enumerable.Repeat((byte)a.Name.Length, 48 * 48 * 4).ToArray();
    public LaunchResult Launch(AppEntry app) { Launched.Add(app); return Result; }
    public byte[]? IconRgba48(AppEntry app) => Icon(app);
}

public class LauncherTests
{
    static async Task<(Rig rig, FakeLauncher launcher, Engine engine)> StartAsync(Config? config = null)
    {
        var rig = await Rig.ConnectedAsync();
        var launcher = new FakeLauncher();
        var engine = new Engine(rig.Conn, new FakeStats(), new FakeMedia(), launcher, config ?? new Config(), rig.Time);
        _ = engine.RunAsync(rig.Token);
        await Wait.Until(() => rig.Current.SentTypes().Contains("apps"), "apps");
        return (rig, launcher, engine);
    }

    [Fact]
    public async Task Connect_SendsIconsBeforeApps()
    {
        var (rig, _, _) = await StartAsync();
        await using var __ = rig;
        var apps = rig.Current.LastSent("apps").GetProperty("apps");
        Assert.Equal(3, apps.GetArrayLength());
        Assert.Equal(0, apps[0].GetProperty("slot").GetInt32());
        Assert.Equal("Spotify", apps[0].GetProperty("name").GetString());
        var iconFrames = rig.Current.SentBinary.Where(f => f[0] == 0x02).ToList();
        Assert.Equal(3, iconFrames.Count);
        var ids = apps.EnumerateArray().Select(a => a.GetProperty("icon_id").GetUInt32()).ToList();
        Assert.Equal(ids, iconFrames.Select(f => BitConverter.ToUInt32(f, 1)));
        Assert.All(ids, id => Assert.NotEqual(0u, id));
        Assert.Equal(3, ids.Distinct().Count());
    }

    [Fact]
    public async Task Connect_SendsDisplayConfig()
    {
        var (rig, _, _) = await StartAsync(new Config { Brightness = 150, IdleDimS = 60 });
        await using var __ = rig;
        await Wait.Until(() => rig.Current.SentTypes().Contains("config"), "config");
        var c = rig.Current.LastSent("config");
        Assert.Equal(150, c.GetProperty("display").GetProperty("brightness").GetInt32());
        Assert.Equal(60, c.GetProperty("display").GetProperty("idle_dim_s").GetInt32());
        Assert.Equal(0, c.GetProperty("printers").GetArrayLength());
    }

    [Fact]
    public async Task Connect_SendsPrinterList_KeysOnlyForKlipper()
    {
        var config = new Config
        {
            Printers =
            [
                new() { Kind = PrinterEntry.Bambu, Name = "P1S", Serial = "SER1", Url = "ignored", Key = "ignored" },
                new() { Kind = PrinterEntry.Klipper, Name = "  A very long printer name, cut  ", Url = "http://voron.lan", Key = "k1" },
                new() { Kind = PrinterEntry.Klipper, Name = "Sovol", Url = "http://sovol.lan" },
            ],
        };
        var (rig, _, _) = await StartAsync(config);
        await using var __ = rig;
        await Wait.Until(() => rig.Current.SentTypes().Contains("config"), "config");
        var c = rig.Current.LastSent("config");
        var p = c.GetProperty("printers");
        Assert.Equal(3, p.GetArrayLength());
        Assert.Equal("bambu", p[0].GetProperty("kind").GetString());
        Assert.False(p[0].TryGetProperty("url", out _));
        Assert.False(p[0].TryGetProperty("key", out _));
        Assert.Equal("A very long printer nam", p[1].GetProperty("name").GetString());
        Assert.Equal("k1", p[1].GetProperty("key").GetString());
        Assert.False(p[2].TryGetProperty("key", out _));
        // Older boards read the first Klipper printer from "moonraker".
        Assert.Equal("http://voron.lan", c.GetProperty("moonraker").GetProperty("url").GetString());
    }

    [Fact]
    public async Task Connect_NeverSendsBambuSecrets()
    {
        var rig = await Rig.ConnectedAsync();
        await using var __ = rig;
        var config = new Config { BambuRegion = "china", Printers = [new() { Kind = PrinterEntry.Bambu, Name = "P1S", Serial = "SER1" }] };
        _ = new Engine(rig.Conn, new FakeStats(), new FakeMedia(), new FakeLauncher(), config, rig.Time).RunAsync(rig.Token);
        await Wait.Until(() => rig.Current.SentTypes().Contains("config"), "config");
        Assert.False(rig.Current.LastSent("config").TryGetProperty("bambu", out _));
    }

    [Fact]
    public async Task Connect_SendsBambuStatus_ThenEveryChange()
    {
        var rig = await Rig.ConnectedAsync();
        await using var __ = rig;
        var bambu = new FakeBambu();
        bambu.Statuses["SER1"] = BambuStatus.NotSetUp with { Phase = BambuPhase.Idle };
        var config = new Config
        {
            Printers =
            [
                new() { Kind = PrinterEntry.Klipper, Name = "Voron", Url = "http://voron.lan" },
                new() { Kind = PrinterEntry.Bambu, Name = "P1S", Serial = "SER1" },
                new() { Kind = PrinterEntry.Bambu, Name = "A1", Serial = "" },
            ],
        };
        _ = new Engine(rig.Conn, new FakeStats(), new FakeMedia(), new FakeLauncher(), config, rig.Time, bambu).RunAsync(rig.Token);
        await Wait.Until(() => rig.Current.SentTypes().Count(t => t == "bambu") == 2, "bambu");
        var sent = rig.Current.AllSent("bambu");
        Assert.Equal(1, sent[0].GetProperty("slot").GetInt32());
        Assert.Equal("idle", sent[0].GetProperty("phase").GetString());
        Assert.Equal(2, sent[1].GetProperty("slot").GetInt32());
        Assert.Equal("not_set_up", sent[1].GetProperty("phase").GetString());

        bambu.Raise("SER1", BambuStatus.NotSetUp with { Phase = BambuPhase.Printing, Pct = 12 });
        await Wait.Until(() => rig.Current.LastSent("bambu").GetProperty("pct").GetInt32() == 12, "change");
        Assert.Equal("printing", rig.Current.LastSent("bambu").GetProperty("phase").GetString());
        Assert.Equal(1, rig.Current.LastSent("bambu").GetProperty("slot").GetInt32());
        bambu.Raise("OTHER", BambuStatus.NotSetUp with { Phase = BambuPhase.Printing });
        await Task.Delay(30);
        Assert.Equal(3, rig.Current.SentTypes().Count(t => t == "bambu"));
    }

    [Fact]
    public async Task MissingIcon_SendsIdZero()
    {
        var rig = await Rig.ConnectedAsync();
        await using var __ = rig;
        var launcher = new FakeLauncher { Icon = _ => null };
        _ = new Engine(rig.Conn, new FakeStats(), new FakeMedia(), launcher, new Config(), rig.Time).RunAsync(rig.Token);
        await Wait.Until(() => rig.Current.SentTypes().Contains("apps"), "apps");
        Assert.Empty(rig.Current.SentBinary.Where(f => f[0] == 0x02));
        Assert.All(rig.Current.LastSent("apps").GetProperty("apps").EnumerateArray(),
            a => Assert.Equal(0u, a.GetProperty("icon_id").GetUInt32()));
    }

    [Fact]
    public async Task Launch_ConfiguredSlot_Launches()
    {
        var (rig, launcher, _) = await StartAsync();
        await using var __ = rig;
        rig.Current.Board("""{"t":"cmd","cmd":"app.launch","slot":1}""");
        await Wait.Until(() => launcher.Launched.Count == 1, "launch");
        Assert.Equal("WhatsApp", launcher.Launched[0].Name);
    }

    [Fact]
    public async Task Launch_SlotOutOfRange_Ignored()
    {
        var (rig, launcher, _) = await StartAsync();
        await using var __ = rig;
        rig.Current.Board("""{"t":"cmd","cmd":"app.launch","slot":3}""");
        rig.Current.Board("""{"t":"cmd","cmd":"app.launch","slot":-1}""");
        rig.Current.Board("""{"t":"cmd","cmd":"app.launch"}""");
        rig.Current.Board("""{"t":"cmd","cmd":"app.launch","slot":0}""");
        await Wait.Until(() => launcher.Launched.Count == 1, "valid launch");
        await Task.Delay(30);
        Assert.Single(launcher.Launched);
        Assert.Equal("Spotify", launcher.Launched[0].Name);
    }

    [Fact]
    public async Task Launch_NotFound_RaisesNotification()
    {
        var (rig, launcher, engine) = await StartAsync();
        await using var __ = rig;
        string? notice = null;
        engine.Notice += n => notice = n;
        launcher.Result = LaunchResult.NotFound;
        rig.Current.Board("""{"t":"cmd","cmd":"app.launch","slot":2}""");
        await Wait.Until(() => notice is not null, "notice");
        Assert.Contains("Gmail", notice);
    }

    [Fact]
    public async Task SettingsChanged_ResendsAppsAndConfig()
    {
        var config = new Config();
        var (rig, _, engine) = await StartAsync(config);
        await using var __ = rig;
        config.Apps.RemoveAt(2);
        await engine.SettingsChangedAsync();
        Assert.Equal(2, rig.Current.LastSent("apps").GetProperty("apps").GetArrayLength());
        Assert.Equal(2, rig.Current.SentTypes().Count(t => t == "config"));
    }
}

sealed class FakeBambu : DeskYolk.Core.Bambu.IBambuSource
{
    public Dictionary<string, BambuStatus> Statuses { get; } = new();
    public BambuStatus Status(string serial) => Statuses.GetValueOrDefault(serial, BambuStatus.NotSetUp);
    public event Action<string, BambuStatus>? Changed;
    public void Raise(string serial, BambuStatus s) { Statuses[serial] = s; Changed?.Invoke(serial, s); }
}
