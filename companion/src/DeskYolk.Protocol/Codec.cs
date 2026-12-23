using System.Buffers;
using System.Text;
using System.Text.Json;

namespace DeskYolk.Protocol;

public static class Codec
{
    public static string Encode(object msg)
    {
        var buf = new ArrayBufferWriter<byte>();
        using (var w = new Utf8JsonWriter(buf))
        {
            w.WriteStartObject();
            switch (msg)
            {
                case PcStats s:
                    w.WriteString("t", "stats");
                    w.WriteNumber("cpu_load", s.CpuLoad);
                    if (s.CpuTemp is { } ct) w.WriteNumber("cpu_temp", ct);
                    w.WriteNumber("gpu_load", s.GpuLoad);
                    if (s.GpuTemp is { } gt) w.WriteNumber("gpu_temp", gt);
                    w.WriteString("gpu_name", s.GpuName);
                    w.WriteNumber("ram_used_mb", s.RamUsedMb);
                    w.WriteNumber("ram_total_mb", s.RamTotalMb);
                    w.WriteNumber("vram_used_mb", s.VramUsedMb);
                    w.WriteNumber("vram_total_mb", s.VramTotalMb);
                    if (s.CpuFanRpm is { } cf) w.WriteNumber("cpu_fan_rpm", MathF.Round(cf));
                    if (s.GpuFanRpm is { } gf) w.WriteNumber("gpu_fan_rpm", MathF.Round(gf));
                    break;
                case MediaInfo m:
                    w.WriteString("t", "media");
                    w.WriteString("title", m.Title);
                    w.WriteString("artist", m.Artist);
                    w.WriteString("app", m.App);
                    w.WriteBoolean("playing", m.Playing);
                    if (m.DurationS > 0)
                    {
                        w.WriteNumber("position", m.PositionS);
                        w.WriteNumber("duration", m.DurationS);
                    }
                    w.WriteNumber("volume", m.Volume);
                    w.WriteNumber("art_id", m.ArtId);
                    break;
                case AppsMessage a:
                    w.WriteString("t", "apps");
                    w.WriteStartArray("apps");
                    foreach (var app in a.Apps.Take(6))
                    {
                        w.WriteStartObject();
                        w.WriteNumber("slot", app.Slot);
                        w.WriteString("name", app.Name);
                        w.WriteNumber("icon_id", app.IconId);
                        w.WriteEndObject();
                    }
                    w.WriteEndArray();
                    break;
                case BoardConfig c:
                    WriteConfig(w, c);
                    break;
                case BambuStatus b:
                    WriteBambu(w, b);
                    break;
                case EnvMessage e:
                    w.WriteString("t", "env");
                    w.WriteNumber("now", e.Now);
                    w.WriteNumber("utc_offset_s", e.UtcOffsetS);
                    w.WriteBoolean("h24", e.H24);
                    if (e.Wx is { } wx)
                    {
                        w.WriteStartObject("wx");
                        w.WriteNumber("temp", MathF.Round(wx.Temp, 1));
                        w.WriteNumber("hi", MathF.Round(wx.Hi, 1));
                        w.WriteNumber("lo", MathF.Round(wx.Lo, 1));
                        w.WriteString("kind", wx.Kind);
                        w.WriteBoolean("day", wx.Day);
                        w.WriteString("place", wx.Place);
                        w.WriteNumber("age", Math.Max(0, e.WxAgeS));
                        w.WriteEndObject();
                    }
                    break;
                case PcCtlMessage p:
                    w.WriteString("t", "pcctl");
                    if (p.MicMuted is { } mic) w.WriteBoolean("mic", mic);
                    else w.WriteNull("mic");
                    w.WriteBoolean("muted", p.Muted);
                    w.WriteString("out", p.Out);
                    if (!string.IsNullOrEmpty(p.Mac)) w.WriteString("mac", p.Mac);
                    if (p.Home.Count > 0)
                    {
                        w.WriteStartArray("home");
                        foreach (var a in p.Home.Take(3)) w.WriteStringValue(a);
                        w.WriteEndArray();
                    }
                    break;
                case ClientHello h:
                    w.WriteString("t", "hello");
                    w.WriteNumber("v", ProtocolInfo.Version);
                    w.WriteString("client", h.Client);
                    w.WriteString("ver", h.Ver);
                    break;
                case AuthRequest a:
                    w.WriteString("t", "auth");
                    w.WriteString("mac", a.Mac);
                    break;
                case PairRequest p:
                    w.WriteString("t", "pair_request");
                    w.WriteString("client", p.Client);
                    break;
                case PairConfirm p:
                    w.WriteString("t", "pair_confirm");
                    w.WriteString("nonce", p.Nonce);
                    w.WriteString("mac", p.Mac);
                    break;
                case OtaBegin o:
                    w.WriteString("t", "ota_begin");
                    w.WriteNumber("size", o.Size);
                    w.WriteString("sha256", o.Sha256);
                    break;
                case OtaEnd:
                    w.WriteString("t", "ota_end");
                    break;
                default:
                    throw new ArgumentException($"not a protocol message: {msg.GetType().Name}", nameof(msg));
            }
            w.WriteEndObject();
        }
        return Encoding.UTF8.GetString(buf.WrittenSpan);
    }

    static void WriteConfig(Utf8JsonWriter w, BoardConfig c)
    {
        w.WriteString("t", "config");
        if (c.Printers is { } printers)
        {
            w.WriteStartArray("printers");
            foreach (var p in printers.Take(6))
            {
                w.WriteStartObject();
                w.WriteString("kind", p.Kind);
                w.WriteString("name", p.Name);
                if (!string.IsNullOrEmpty(p.Url)) w.WriteString("url", p.Url);
                if (!string.IsNullOrEmpty(p.Key)) w.WriteString("key", p.Key);
                w.WriteEndObject();
            }
            w.WriteEndArray();
            // Boards before 0.4 read only this: their one Klipper printer.
            var first = printers.FirstOrDefault(p => p.Kind == "klipper");
            w.WriteStartObject("moonraker");
            w.WriteString("url", first?.Url ?? "");
            w.WriteString("key", first?.Key ?? "");
            w.WriteEndObject();
        }
        if (c.Brightness is not null || c.IdleDimS is not null)
        {
            w.WriteStartObject("display");
            if (c.Brightness is { } br) w.WriteNumber("brightness", br);
            if (c.IdleDimS is { } d) w.WriteNumber("idle_dim_s", d);
            w.WriteEndObject();
        }
    }

    static void WriteBambu(Utf8JsonWriter w, BambuStatus b)
    {
        w.WriteString("t", "bambu");
        if (b.Slot is { } slot) w.WriteNumber("slot", slot);
        w.WriteString("phase", b.Phase switch
        {
            BambuPhase.NotSetUp => "not_set_up",
            BambuPhase.Offline => "offline",
            BambuPhase.Preparing => "preparing",
            BambuPhase.Printing => "printing",
            BambuPhase.Paused => "paused",
            BambuPhase.Finished => "finished",
            BambuPhase.Failed => "failed",
            _ => "idle",
        });
        w.WriteString("file", b.File);
        w.WriteNumber("pct", b.Pct);
        w.WriteNumber("remain_min", b.RemainMin);
        w.WriteNumber("layer", b.Layer);
        w.WriteNumber("layers", b.Layers);
        w.WriteNumber("nozzle", b.Nozzle);
        w.WriteNumber("nozzle_target", b.NozzleTarget);
        w.WriteNumber("bed", b.Bed);
        w.WriteNumber("bed_target", b.BedTarget);
        if (b.Color != 0) w.WriteString("color", $"#{b.Color & 0xFFFFFF:X6}");
        w.WriteString("error", b.Error);
        w.WriteBoolean("token_expired", b.TokenExpired);
    }

    public static IncomingMessage Decode(string json)
    {
        try
        {
            using var doc = JsonDocument.Parse(json);
            var r = doc.RootElement;
            if (r.ValueKind != JsonValueKind.Object) return new UnknownMessage(null);
            var t = Str(r, "t");
            return t switch
            {
                "hello" => new HelloMessage(Str(r, "nonce") ?? "", Int(r, "v") ?? 1, Str(r, "fw") ?? "",
                    r.TryGetProperty("paired", out var p) && p.ValueKind == JsonValueKind.True),
                "auth_ok" => new AuthOkMessage(),
                "paired" => new PairedMessage(),
                "pair_code" => new PairCodeMessage(Int(r, "digits") ?? 6, Int(r, "expires_s") ?? 120),
                "cmd" => new CmdMessage(new Command(Str(r, "cmd") ?? "", Int(r, "slot"), Int(r, "value"))),
                "state" => new StateMessage(Str(r, "fw") ?? "", Int(r, "rssi") ?? 0,
                    (uint)Math.Max(0, Int(r, "uptime_s") ?? 0), (uint)Math.Max(0, Int(r, "heap") ?? 0)),
                "ota_progress" => new OtaProgressMessage(Int(r, "pct") ?? 0),
                "ota_done" => new OtaDoneMessage(),
                "error" => new ErrorMessage(Str(r, "code") ?? ""),
                _ => new UnknownMessage(t),
            };
        }
        catch (JsonException)
        {
            return new UnknownMessage(null);
        }
    }

    static string? Str(JsonElement r, string name) =>
        r.TryGetProperty(name, out var v) && v.ValueKind == JsonValueKind.String ? v.GetString() : null;

    static int? Int(JsonElement r, string name) =>
        r.TryGetProperty(name, out var v) && v.ValueKind == JsonValueKind.Number && v.TryGetInt64(out var n)
            ? (int)Math.Clamp(n, int.MinValue, int.MaxValue)
            : null;
}
