using MQTTnet;
using MQTTnet.Client;
using MQTTnet.Adapter;
using MQTTnet.Formatter;

namespace DeskYolk.Core.Bambu;

/// <summary>IBambuMqtt over MQTTnet: MQTT 3.1.1 on port 8883, TLS checked against the system's roots.</summary>
public sealed class MqttNetBambu : IBambuMqtt
{
    readonly IMqttClient _client = new MqttFactory().CreateMqttClient();

    public MqttNetBambu()
    {
        _client.ApplicationMessageReceivedAsync += e =>
        {
            Message?.Invoke(e.ApplicationMessage.Topic ?? "", e.ApplicationMessage.ConvertPayloadToString() ?? "");
            return Task.CompletedTask;
        };
        _client.DisconnectedAsync += e =>
        {
            if (e.ClientWasConnected) Disconnected?.Invoke();
            return Task.CompletedTask;
        };
    }

    public event Action<string, string>? Message;
    public event Action? Disconnected;

    public async Task<MqttConnectResult> ConnectAsync(string host, string username, string password, CancellationToken ct)
    {
        var options = new MqttClientOptionsBuilder()
            .WithTcpServer(host, 8883)
            .WithProtocolVersion(MqttProtocolVersion.V311)
            .WithCredentials(username, password)
            .WithClientId("deskyolk_" + Guid.NewGuid().ToString("N")[..12])
            .WithCleanSession()
            .WithKeepAlivePeriod(TimeSpan.FromSeconds(30))
            .WithTimeout(TimeSpan.FromSeconds(15))
            .WithTlsOptions(o => o.UseTls())
            .Build();
        try
        {
            var r = await _client.ConnectAsync(options, ct).ConfigureAwait(false);
            return Map(r.ResultCode);
        }
        catch (MqttConnectingFailedException e) { return Map(e.ResultCode); }
        catch (Exception e) when (e is not OperationCanceledException || !ct.IsCancellationRequested) { return MqttConnectResult.Failed; }
    }

    static MqttConnectResult Map(MqttClientConnectResultCode code) => code switch
    {
        MqttClientConnectResultCode.Success => MqttConnectResult.Ok,
        MqttClientConnectResultCode.BadUserNameOrPassword or MqttClientConnectResultCode.NotAuthorized => MqttConnectResult.AuthFailed,
        _ => MqttConnectResult.Failed,
    };

    public Task SubscribeAsync(string topic, CancellationToken ct) =>
        _client.SubscribeAsync(new MqttClientSubscribeOptionsBuilder().WithTopicFilter(f => f.WithTopic(topic)).Build(), ct);

    public Task PublishAsync(string topic, string payload, CancellationToken ct) =>
        _client.PublishStringAsync(topic, payload, cancellationToken: ct);

    public async ValueTask DisposeAsync()
    {
        try
        {
            if (_client.IsConnected) await _client.DisconnectAsync().ConfigureAwait(false);
        }
        catch (Exception) { }
        _client.Dispose();
    }
}
