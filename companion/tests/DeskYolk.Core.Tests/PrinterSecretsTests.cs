using System.Text;
using DeskYolk.Core;
using Xunit;

namespace DeskYolk.Core.Tests;

public class PrinterSecretsTests
{
    static List<PrinterEntry> Printers() =>
    [
        new() { Kind = PrinterEntry.Bambu, Name = "P1S", Serial = "SER1" },
        new() { Kind = PrinterEntry.Klipper, Name = "Voron", Url = "http://voron:7125" },
        new() { Kind = PrinterEntry.Klipper, Name = "Sovol", Url = "http://sovol:7125" },
    ];

    [Fact]
    public void RoundTrip_KeysByPrinterId()
    {
        var a = Printers();
        a[1].Key = "k-voron";
        a[2].Key = "k-sovol";
        a[0].Key = "ignored";  // only Klipper printers carry keys
        var bytes = PrinterSecrets.Encode(a);

        var b = a.Select(p => { var c = p.Clone(); c.Key = null; return c; }).Reverse().ToList();
        PrinterSecrets.Apply(bytes, b);
        Assert.Equal("k-sovol", b[0].Key);
        Assert.Equal("k-voron", b[1].Key);
        Assert.Null(b[2].Key);
    }

    [Fact]
    public void Encode_NoKeys_IsNull() => Assert.Null(PrinterSecrets.Encode(Printers()));

    [Fact]
    public void Apply_LegacyBareKey_GoesToFirstKlipper()
    {
        var p = Printers();
        PrinterSecrets.Apply(Encoding.UTF8.GetBytes("old-key"), p);
        Assert.Null(p[0].Key);
        Assert.Equal("old-key", p[1].Key);
        Assert.Null(p[2].Key);
    }

    [Fact]
    public void Apply_DamagedOrMissing_ClearsKeys()
    {
        var p = Printers();
        p[1].Key = "stale";
        PrinterSecrets.Apply(Encoding.UTF8.GetBytes("{not json"), p);
        Assert.All(p, x => Assert.Null(x.Key));
        p[1].Key = "stale";
        PrinterSecrets.Apply(null, p);
        Assert.Null(p[1].Key);
    }
}
