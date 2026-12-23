using System.Security.Cryptography;
using System.Text;
using DeskYolk.Core;

namespace DeskYolk.Companion.Windows;

/// <summary>A small file encrypted for the current Windows user (DPAPI) in %LOCALAPPDATA%\DeskYolk.</summary>
public sealed class DpapiFile(string name, string purpose)
{
    // "DeskBuddy" is the old name: files saved before the rename must still decrypt.
    readonly byte[] _entropy = Encoding.UTF8.GetBytes("DeskBuddy." + purpose);
    public string FilePath { get; } = Path.Combine(Install.DataDir, name);

    public byte[]? Read()
    {
        try
        {
            return File.Exists(FilePath)
                ? ProtectedData.Unprotect(File.ReadAllBytes(FilePath), _entropy, DataProtectionScope.CurrentUser)
                : null;
        }
        catch (Exception) { return null; }  // another user's or a damaged file: treat as absent
    }

    public void Write(byte[] plain)
    {
        Directory.CreateDirectory(Install.DataDir);
        var tmp = FilePath + ".tmp";
        File.WriteAllBytes(tmp, ProtectedData.Protect(plain, _entropy, DataProtectionScope.CurrentUser));
        File.Move(tmp, FilePath, overwrite: true);
    }

    public void Delete()
    {
        try { File.Delete(FilePath); } catch (IOException) { }
    }
}

/// <summary>The pairing key shared with the board.</summary>
public sealed class DpapiKeyStore : IKeyStore
{
    readonly DpapiFile _file = new("board.key", "BoardKey.v1");
    public byte[]? Load() => _file.Read() is { Length: 32 } k ? k : null;
    public void Save(byte[] key) => _file.Write(key);
    public void Clear() => _file.Delete();
}

/// <summary>The Klipper printers' Moonraker API keys, kept out of config.json.</summary>
public sealed class SecretStore
{
    readonly DpapiFile _file = new("secrets.bin", "Secrets.v1");

    public void Load(IList<PrinterEntry> printers) => PrinterSecrets.Apply(_file.Read(), printers);

    public void Save(IEnumerable<PrinterEntry> printers)
    {
        if (PrinterSecrets.Encode(printers) is { } b) _file.Write(b);
        else _file.Delete();
    }
}
