using DeskYolk.Core;

namespace DeskYolk.Core.Tests;

public sealed class ConfigTests : IDisposable
{
    readonly string _dir = Directory.CreateTempSubdirectory("deskyolk-test-").FullName;
    string PathIn(string name) => Path.Combine(_dir, name);
    public void Dispose() => Directory.Delete(_dir, true);

    [Fact]
    public void Load_Missing_GivesDefaults()
    {
        var c = Config.Load(PathIn("config.json"));
        Assert.Equal(new[] { "Spotify", "WhatsApp", "Gmail" }, c.Apps.Select(a => a.Name));
        Assert.Equal("spotify:", c.Apps[0].Target);
        Assert.Equal("global", c.BambuRegion);
        Assert.Equal(200, c.Brightness);
        Assert.Equal(300, c.IdleDimS);
    }

    [Fact]
    public void Load_Corrupt_GivesDefaults()
    {
        File.WriteAllText(PathIn("config.json"), "{ not json");
        Assert.Equal(3, Config.Load(PathIn("config.json")).Apps.Count);
    }

    [Fact]
    public void Config_ClampsToSixApps()
    {
        var c = new Config();
        c.Apps.Clear();
        for (int i = 0; i < 9; i++) c.Apps.Add(new AppEntry($"App {i}", $"app{i}.exe", null));
        var path = PathIn("config.json");
        c.Save(path);
        var back = Config.Load(path);
        Assert.Equal(6, back.Apps.Count);
        Assert.Equal("App 5", back.Apps[^1].Name);
    }

    [Fact]
    public void Config_RoundTrip()
    {
        var c = new Config
        {
            ManualAddress = "192.0.2.10",
            BambuRegion = "china",
            Printers =
            [
                new() { Kind = PrinterEntry.Klipper, Name = "Voron", Url = "http://printer.lan:7125" },
                new() { Kind = PrinterEntry.Bambu, Name = "P1S", Serial = "01P00A000000000" },
            ],
            Brightness = 120,
            IdleDimS = 0,
        };
        c.Apps.Clear();
        c.Apps.Add(new AppEntry("Notepad", @"C:\Windows\notepad.exe", "readme.txt"));
        var path = PathIn("sub/config.json");
        c.Save(path);
        var back = Config.Load(path);
        Assert.Equal(c.ManualAddress, back.ManualAddress);
        Assert.Equal("china", back.BambuRegion);
        Assert.Equal(2, back.Printers.Count);
        Assert.Equal(c.Printers[0].Id, back.Printers[0].Id);
        Assert.Equal(("klipper", "Voron", "http://printer.lan:7125"), (back.Printers[0].Kind, back.Printers[0].Name, back.Printers[0].Url));
        Assert.Equal(("bambu", "P1S", "01P00A000000000"), (back.Printers[1].Kind, back.Printers[1].Name, back.Printers[1].Serial));
        Assert.Equal(120, back.Brightness);
        Assert.Equal(0, back.IdleDimS);
        Assert.Equal(c.Apps, back.Apps);
    }

    [Fact]
    public void Config_NoSecretsInJson()
    {
        var c = new Config { Printers = [new() { Kind = PrinterEntry.Klipper, Name = "V", Url = "http://v", Key = "moonraker-secret-key" }] };
        var path = PathIn("config.json");
        c.Save(path);
        var json = File.ReadAllText(path);
        Assert.DoesNotContain("moonraker-secret-key", json);
        Assert.DoesNotContain("token", json, StringComparison.OrdinalIgnoreCase);
        Assert.DoesNotContain("password", json, StringComparison.OrdinalIgnoreCase);
    }

    [Fact]
    public void LegacyPrinters_MoveIntoTheList()
    {
        File.WriteAllText(PathIn("config.json"),
            """{"MoonrakerUrl":"http://sovol.lan:7125","BambuSerial":"SER1","BambuRegion":"china"}""");
        var c = Config.Load(PathIn("config.json"));
        Assert.Equal(2, c.Printers.Count);
        Assert.Equal(("klipper", "http://sovol.lan:7125"), (c.Printers[0].Kind, c.Printers[0].Url));
        Assert.Equal(("bambu", "SER1"), (c.Printers[1].Kind, c.Printers[1].Serial));
        Assert.Null(c.MoonrakerUrl);
        Assert.True(c.Migrated);
        c.Save(PathIn("config.json"));
        var json = File.ReadAllText(PathIn("config.json"));
        Assert.DoesNotContain("MoonrakerUrl", json);
        Assert.DoesNotContain("BambuSerial", json);
        var again = Config.Load(PathIn("config.json"));
        Assert.Equal(2, again.Printers.Count);
        Assert.Equal(c.Printers[0].Id, again.Printers[0].Id);
        Assert.False(again.Migrated);
    }

    [Fact]
    public void Printers_CappedAtSix_AndBlankKindsDropped()
    {
        var list = string.Join(",", Enumerable.Range(0, 8).Select(i => $$"""{"Kind":"klipper","Name":"P{{i}}"}"""));
        File.WriteAllText(PathIn("config.json"), $$"""{"Printers":[{"Kind":""},{{list}}]}""");
        var c = Config.Load(PathIn("config.json"));
        Assert.Equal(6, c.Printers.Count);
        Assert.Equal("P0", c.Printers[0].Name);
        Assert.All(c.Printers, p => Assert.NotEqual(Guid.Empty, p.Id));
    }

    [Fact]
    public void Dashboard_Defaults()
    {
        var c = Config.Load(PathIn("config.json"));
        Assert.Equal(new[] { "mic", "output", "lock" }, c.HomeActions);
        Assert.Equal("", c.City);
    }

    [Fact]
    public void Dashboard_RoundTrips()
    {
        var c = new Config { City = "Springfield", Fahrenheit = true, HomeActions = ["lock", "sleep", "mute"] };
        c.Save(PathIn("config.json"));
        var back = Config.Load(PathIn("config.json"));
        Assert.Equal("Springfield", back.City);
        Assert.True(back.Fahrenheit);
        Assert.Equal(new[] { "lock", "sleep", "mute" }, back.HomeActions);
    }

    [Fact]
    public void HomeActions_InvalidOrShort_FallsBackToDefaults()
    {
        File.WriteAllText(PathIn("config.json"), """{"HomeActions":["lock","bogus"]}""");
        Assert.Equal(new[] { "mic", "output", "lock" }, Config.Load(PathIn("config.json")).HomeActions);
        File.WriteAllText(PathIn("config.json"), """{"HomeActions":["lock","lock","mute"]}""");
        Assert.Equal(new[] { "mic", "output", "lock" }, Config.Load(PathIn("config.json")).HomeActions);
    }
}
