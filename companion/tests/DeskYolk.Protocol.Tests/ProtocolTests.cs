using System.Text.Json;
using DeskYolk.Protocol;

namespace DeskYolk.Protocol.Tests;

public class ProtocolTests
{
    static JsonElement Parse(string json) => JsonDocument.Parse(json).RootElement;

    [Fact]
    public void Encode_Stats_OmitsNullCpuTemp()
    {
        var json = Codec.Encode(new PcStats(12.5f, null, 30, 61, 12000, 32768, 2048, 12288, "RTX 4070"));
        var root = Parse(json);
        Assert.Equal("stats", root.GetProperty("t").GetString());
        Assert.False(root.TryGetProperty("cpu_temp", out _));
        Assert.Equal(12.5, root.GetProperty("cpu_load").GetDouble());
        Assert.Equal(61, root.GetProperty("gpu_temp").GetDouble());
        Assert.Equal(32768u, root.GetProperty("ram_total_mb").GetUInt32());
        Assert.Equal("RTX 4070", root.GetProperty("gpu_name").GetString());
    }

    [Fact]
    public void Encode_Stats_WritesFansWhenKnown()
    {
        var root = Parse(Codec.Encode(new PcStats(1, null, 2, null, 1, 2, 3, 4, "") { CpuFanRpm = 1250, GpuFanRpm = 0 }));
        Assert.Equal(1250, root.GetProperty("cpu_fan_rpm").GetDouble());
        Assert.Equal(0, root.GetProperty("gpu_fan_rpm").GetDouble());
    }

    [Fact]
    public void Encode_Stats_OmitsUnknownFans()
    {
        var root = Parse(Codec.Encode(new PcStats(1, null, 2, null, 1, 2, 3, 4, "")));
        Assert.False(root.TryGetProperty("cpu_fan_rpm", out _));
        Assert.False(root.TryGetProperty("gpu_fan_rpm", out _));
    }

    [Fact]
    public void Encode_Config_NestsGroups()
    {
        var json = Codec.Encode(new BoardConfig(
            [new("bambu", "P1S"), new("klipper", "Voron", "http://printer.local:7125", "key1")], 200, 300));
        var root = Parse(json);
        Assert.Equal("config", root.GetProperty("t").GetString());
        var printers = root.GetProperty("printers");
        Assert.Equal(2, printers.GetArrayLength());
        Assert.Equal("bambu", printers[0].GetProperty("kind").GetString());
        Assert.Equal("P1S", printers[0].GetProperty("name").GetString());
        Assert.False(printers[0].TryGetProperty("url", out _));
        Assert.Equal("http://printer.local:7125", printers[1].GetProperty("url").GetString());
        Assert.Equal("key1", printers[1].GetProperty("key").GetString());
        // Boards before 0.4 read their one Klipper printer from here.
        Assert.Equal("http://printer.local:7125", root.GetProperty("moonraker").GetProperty("url").GetString());
        Assert.Equal("key1", root.GetProperty("moonraker").GetProperty("key").GetString());
        Assert.False(root.TryGetProperty("bambu", out _));  // the PC app holds the Bambu session
        Assert.Equal(200, root.GetProperty("display").GetProperty("brightness").GetInt32());
        Assert.Equal(300, root.GetProperty("display").GetProperty("idle_dim_s").GetInt32());
    }

    [Fact]
    public void Encode_Config_OmitsAbsentGroups()
    {
        var root = Parse(Codec.Encode(new BoardConfig(null, 120, null)));
        Assert.False(root.TryGetProperty("printers", out _));
        Assert.False(root.TryGetProperty("moonraker", out _));
        Assert.False(root.GetProperty("display").TryGetProperty("idle_dim_s", out _));
    }

    [Fact]
    public void Encode_Bambu_AllFields()
    {
        var root = Parse(Codec.Encode(new BambuStatus(BambuPhase.Printing, "Cable clip v2", 42, 73, 57, 210,
            219.94f, 220, 64.97f, 65, 0xFF00AE42, "HMS 0700_8000_0002_0001", false)));
        Assert.Equal("bambu", root.GetProperty("t").GetString());
        Assert.Equal("printing", root.GetProperty("phase").GetString());
        Assert.Equal("Cable clip v2", root.GetProperty("file").GetString());
        Assert.Equal(42, root.GetProperty("pct").GetInt32());
        Assert.Equal(73, root.GetProperty("remain_min").GetInt32());
        Assert.Equal(57, root.GetProperty("layer").GetInt32());
        Assert.Equal(210, root.GetProperty("layers").GetInt32());
        Assert.Equal(219.94, root.GetProperty("nozzle").GetDouble(), 2);
        Assert.Equal(220, root.GetProperty("nozzle_target").GetDouble());
        Assert.Equal(64.97, root.GetProperty("bed").GetDouble(), 2);
        Assert.Equal(65, root.GetProperty("bed_target").GetDouble());
        Assert.Equal("#00AE42", root.GetProperty("color").GetString());
        Assert.Equal("HMS 0700_8000_0002_0001", root.GetProperty("error").GetString());
        Assert.False(root.GetProperty("token_expired").GetBoolean());
    }

    [Fact]
    public void Encode_Bambu_Slot_OnlyWhenSet()
    {
        Assert.Equal(3, Parse(Codec.Encode(BambuStatus.NotSetUp with { Slot = 3 })).GetProperty("slot").GetInt32());
        Assert.False(Parse(Codec.Encode(BambuStatus.NotSetUp)).TryGetProperty("slot", out _));
    }

    [Fact]
    public void Encode_Config_EmptyPrinterList_ClearsOlderBoardsKlipper()
    {
        var root = Parse(Codec.Encode(new BoardConfig([], null, null)));
        Assert.Equal(0, root.GetProperty("printers").GetArrayLength());
        Assert.Equal("", root.GetProperty("moonraker").GetProperty("url").GetString());
    }

    [Theory]
    [InlineData(BambuPhase.NotSetUp, "not_set_up")]
    [InlineData(BambuPhase.Offline, "offline")]
    [InlineData(BambuPhase.Idle, "idle")]
    [InlineData(BambuPhase.Preparing, "preparing")]
    [InlineData(BambuPhase.Paused, "paused")]
    [InlineData(BambuPhase.Finished, "finished")]
    [InlineData(BambuPhase.Failed, "failed")]
    public void Encode_Bambu_PhaseNames(BambuPhase phase, string name)
    {
        var root = Parse(Codec.Encode(BambuStatus.NotSetUp with { Phase = phase }));
        Assert.Equal(name, root.GetProperty("phase").GetString());
    }

    [Fact]
    public void Encode_Bambu_NoSpool_OmitsColour()
    {
        var root = Parse(Codec.Encode(BambuStatus.NotSetUp with { Phase = BambuPhase.Idle, TokenExpired = true }));
        Assert.False(root.TryGetProperty("color", out _));
        Assert.True(root.GetProperty("token_expired").GetBoolean());
        // Black is a real spool colour, not "none".
        root = Parse(Codec.Encode(BambuStatus.NotSetUp with { Color = 0xFF000000 }));
        Assert.Equal("#000000", root.GetProperty("color").GetString());
    }

    [Fact]
    public void Decode_Cmd_AppLaunch_ReadsSlot()
    {
        var msg = Codec.Decode("""{"t":"cmd","cmd":"app.launch","slot":2}""");
        var cmd = Assert.IsType<CmdMessage>(msg);
        Assert.Equal("app.launch", cmd.Command.Cmd);
        Assert.Equal(2, cmd.Command.Slot);
        Assert.Null(cmd.Command.Value);
    }

    [Fact]
    public void Decode_Hello_ReadsNonceVersionFw()
    {
        var msg = Assert.IsType<HelloMessage>(Codec.Decode(
            """{"t":"hello","v":1,"fw":"0.1.0","nonce":"9f2c4b7e01d35a68c0e4f1a2b3c4d5e6","paired":true}"""));
        Assert.Equal("9f2c4b7e01d35a68c0e4f1a2b3c4d5e6", msg.Nonce);
        Assert.Equal(1, msg.Version);
        Assert.Equal("0.1.0", msg.Fw);
        Assert.True(msg.Paired);
    }

    [Theory]
    [InlineData("""{"t":"ota_progress","pct":42}""", typeof(OtaProgressMessage))]
    [InlineData("""{"t":"ota_done"}""", typeof(OtaDoneMessage))]
    [InlineData("""{"t":"auth_ok"}""", typeof(AuthOkMessage))]
    [InlineData("""{"t":"paired"}""", typeof(PairedMessage))]
    [InlineData("""{"t":"pair_code","digits":6,"expires_s":120}""", typeof(PairCodeMessage))]
    [InlineData("""{"t":"state","fw":"0.1.0","rssi":-58,"uptime_s":3600,"heap":81234}""", typeof(StateMessage))]
    [InlineData("""{"t":"error","code":"busy"}""", typeof(ErrorMessage))]
    public void Decode_BoardReplies(string json, Type expected) => Assert.IsType(expected, Codec.Decode(json));

    [Theory]
    [InlineData("""{"t":"teleport"}""")]
    [InlineData("""not json""")]
    [InlineData("""[1,2]""")]
    [InlineData("""{"x":1}""")]
    public void Decode_UnknownType_ReturnsUnknown(string json) => Assert.IsType<UnknownMessage>(Codec.Decode(json));

    [Fact]
    public void Pairing_KnownVector_MatchesFirmware()
    {
        var key = Enumerable.Range(0, 32).Select(i => (byte)i).ToArray();
        Assert.Equal("5307f8dbf6502f6902556d4bb5ecac10b1ed5666c5cd08dab8ace1d813ca2cda", Pairing.Mac(key, "0123456789abcdef"));
        Assert.Equal("77ada289ffb9318a53a087b097970a068fb60046d95de4ba1f9f51f80552e623",
            Convert.ToHexString(Pairing.DeriveKey(123456, "00112233445566778899aabbccddeeff")).ToLowerInvariant());
    }

    [Fact]
    public void Frames_Art_HeaderLayout()
    {
        var payload = new byte[Frames.ArtBytes];
        var f = Frames.Art(0x01020304, payload);
        Assert.Equal(5 + 18432, f.Length);
        Assert.Equal(new byte[] { 0x01, 0x04, 0x03, 0x02, 0x01 }, f[..5]);
    }

    [Fact]
    public void Frames_OtaChunk_IdIsByteOffset()
    {
        var f = Frames.OtaChunk(8192, new byte[] { 0xAA });
        Assert.Equal(new byte[] { 0x03, 0x00, 0x20, 0x00, 0x00, 0xAA }, f);
    }

    [Fact]
    public void Frames_Art_WrongSize_Throws() => Assert.Throws<ArgumentException>(() => Frames.Art(1, new byte[10]));

    [Fact]
    public void Rgb565_PureRed_Is_F800()
    {
        var px = Rgb565.FromRgba(new byte[] { 255, 0, 0, 255 }, 1, 1);
        Assert.Equal(new byte[] { 0x00, 0xF8 }, px);
    }

    [Fact]
    public void Encode_Env_WithWeather()
    {
        var root = Parse(Codec.Encode(new EnvMessage(1797436800, -18000, false,
            new Weather(7.4f, 9f, -2.5f, "rain", false, "Springfield"))));
        Assert.Equal("env", root.GetProperty("t").GetString());
        Assert.Equal(1797436800L, root.GetProperty("now").GetInt64());
        Assert.Equal(-18000, root.GetProperty("utc_offset_s").GetInt32());
        Assert.False(root.GetProperty("h24").GetBoolean());
        var wx = root.GetProperty("wx");
        Assert.Equal(7.4, wx.GetProperty("temp").GetDouble(), 3);
        Assert.Equal(-2.5, wx.GetProperty("lo").GetDouble(), 3);
        Assert.Equal("rain", wx.GetProperty("kind").GetString());
        Assert.False(wx.GetProperty("day").GetBoolean());
        Assert.Equal("Springfield", wx.GetProperty("place").GetString());
    }

    [Fact]
    public void Encode_Env_WritesWeatherAge()
    {
        var root = Parse(Codec.Encode(new EnvMessage(100, 0, true, new Weather(1f, 2f, 0f, "clear", true, "X"), 900)));
        Assert.Equal(900, root.GetProperty("wx").GetProperty("age").GetInt32());
    }

    [Fact]
    public void Encode_Env_OmitsWeatherWhenNone()
    {
        var root = Parse(Codec.Encode(new EnvMessage(100, 3600, true, null)));
        Assert.False(root.TryGetProperty("wx", out _));
        Assert.True(root.GetProperty("h24").GetBoolean());
    }

    [Fact]
    public void Encode_PcCtl_Full()
    {
        var root = Parse(Codec.Encode(new PcCtlMessage(true, false, "Headphones", "0A:1B:2C:3D:4E:5F", ["lock", "mic", "mute"])));
        Assert.Equal("pcctl", root.GetProperty("t").GetString());
        Assert.True(root.GetProperty("mic").GetBoolean());
        Assert.False(root.GetProperty("muted").GetBoolean());
        Assert.Equal("Headphones", root.GetProperty("out").GetString());
        Assert.Equal("0A:1B:2C:3D:4E:5F", root.GetProperty("mac").GetString());
        Assert.Equal(["lock", "mic", "mute"], root.GetProperty("home").EnumerateArray().Select(e => e.GetString()!).ToArray());
    }

    [Fact]
    public void Encode_PcCtl_NoMicIsNull_NoMacOmitted()
    {
        var root = Parse(Codec.Encode(new PcCtlMessage(null, true, "", null, [])));
        Assert.Equal(JsonValueKind.Null, root.GetProperty("mic").ValueKind);
        Assert.False(root.TryGetProperty("mac", out _));
        Assert.False(root.TryGetProperty("home", out _));
    }
}
