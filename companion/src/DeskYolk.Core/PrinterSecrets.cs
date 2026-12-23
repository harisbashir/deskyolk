using System.Text;
using System.Text.Json;

namespace DeskYolk.Core;

/// <summary>
/// The Klipper API keys as stored in the app's secret file: a JSON object from printer id to key.
/// Before 0.4 the file held one bare key; that goes to the first Klipper printer.
/// </summary>
public static class PrinterSecrets
{
    /// <summary>Fills <see cref="PrinterEntry.Key"/> of each Klipper printer from <paramref name="stored"/>.</summary>
    public static void Apply(byte[]? stored, IList<PrinterEntry> printers)
    {
        foreach (var p in printers) p.Key = null;
        if (stored is not { Length: > 0 }) return;
        var text = Encoding.UTF8.GetString(stored);
        if (!text.TrimStart().StartsWith('{'))
        {
            if (printers.FirstOrDefault(p => p.Kind == PrinterEntry.Klipper) is { } first) first.Key = text;
            return;
        }
        Dictionary<string, string>? keys = null;
        try { keys = JsonSerializer.Deserialize<Dictionary<string, string>>(text); }
        catch (JsonException) { }
        if (keys is null) return;
        foreach (var p in printers)
            if (p.Kind == PrinterEntry.Klipper && keys.TryGetValue(p.Id.ToString(), out var k) && k.Length > 0)
                p.Key = k;
    }

    /// <summary>The bytes to store for these printers, or null when none has a key.</summary>
    public static byte[]? Encode(IEnumerable<PrinterEntry> printers)
    {
        var keys = printers
            .Where(p => p.Kind == PrinterEntry.Klipper && !string.IsNullOrEmpty(p.Key))
            .ToDictionary(p => p.Id.ToString(), p => p.Key!);
        return keys.Count == 0 ? null : JsonSerializer.SerializeToUtf8Bytes(keys);
    }
}
