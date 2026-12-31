using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.Linq;
using System.Text;
using System.Threading;
using BatteryMonitor.Models;

namespace BatteryMonitor.Services
{
    // 同一窗口一次只执行一个操作。所有 HID 和 Core Audio 调用在后台线程进行。
    internal sealed class Zg4Device(string deviceId, CancellationToken cancellation)
    {
        private const int ReadProperty = 0;
        private const int WriteDevice = 1;
        private const int ReadReceiver = 2;
        private const int WriteReceiver = 3;
        private const ushort Zg4Mid = 0x1005;

        internal sealed record Audio(Zg4Audio.State Windows, bool? MicrophoneMuted, int? MicEffect,
            int? Surround, bool? PromptMuted, int? PromptVolume)
        {
            public bool Complete => Windows is { PlaybackVolume: not null, PlaybackMuted: not null,
                MicrophoneVolume: not null, MicrophoneMonitor: not null } && MicrophoneMuted.HasValue &&
                MicEffect.HasValue && Surround.HasValue && PromptMuted.HasValue && PromptVolume.HasValue;
        }

        internal sealed record Identity(ushort Pdid, ushort Mid);
        internal sealed record Info(Identity Model, string? Firmware, string? Mac);
        internal sealed record Timer(int Minutes, int Remaining);
        internal sealed record Lighting(int Mode, int Speed, int Brightness, byte Red, byte Green, byte Blue);
        internal sealed record Settings(Info Receiver, string? ReceiverName, bool? DockConnected, Lighting? Light,
            Info? Headset, Audio? Sound, Timer? Shutdown, byte[]? Eq, byte[]? DockIds);
        internal enum ResetAction { RestoreDefaults, FactoryReset, Unbind }

        private int Exchange(int operation, int command, byte[] parameters, byte[] response)
        {
            cancellation.ThrowIfCancellationRequested();
            int result = NativeCore.RapooCore_Zg4Exchange(deviceId, operation, command,
                parameters, parameters.Length, response, response.Length);
            if (result < 0)
                AppLog.Warn("ZG4", $"通道 {operation}，指令 0x{command:X2}，返回 {result}");
            if (result == -1) throw new InvalidOperationException("接收器已断开，请重新连接后刷新。");
            return result;
        }

        private byte[]? Read(int command, int channel = ReadProperty)
        {
            byte[] response = new byte[256];
            int size = Exchange(channel, command, [], response);
            if (size is -2 or -5) size = Exchange(channel, command, [], response);
            return size > 0 ? response[..size] : null;
        }

        // 只重试查询。设置命令即使超时也有可能生效，按实际读回值确认。
        private bool Write(int command, byte[] parameters, int channel = WriteDevice) =>
            Exchange(channel, command, parameters, []) == 0;

        private Identity Identify(int channel)
        {
            var data = Read(0x06, channel);
            if (data is not { Length: >= 4 }) throw new InvalidOperationException("无法读取设备型号，请刷新重试。");
            var id = new Identity(BinaryPrimitives.ReadUInt16LittleEndian(data),
                BinaryPrimitives.ReadUInt16LittleEndian(data.AsSpan(2)));
            if (id.Mid != Zg4Mid) throw new InvalidOperationException($"设备型号 0x{id.Mid:X4} 与 ZG4 不匹配。");
            return id;
        }

        private bool HeadsetOnline() => Read(0x02, ReadReceiver) switch
        {
            [1] => true,
            [0] => false,
            _ => throw new InvalidOperationException("无法读取连接状态，请刷新重试。")
        };

        private void RequireHeadset()
        {
            if (!HeadsetOnline()) throw new InvalidOperationException("耳机已断开，请重新连接后刷新。");
            Identify(ReadProperty);
        }

        private Info ReadInfo(int channel)
        {
            var model = Identify(channel);
            var fw = Read(0x04, channel);
            var mac = Read(0x05, channel);
            return new(model, fw is { Length: >= 3 } ? string.Join(".", fw.Take(4)) : null,
                mac is { Length: >= 6 } ? BitConverter.ToString(mac, 0, 6).Replace('-', ':') : null);
        }

        public Settings ReadSettings()
        {
            if (!NativeCore.RapooCore_IsZg4(deviceId)) throw new InvalidOperationException("请连接 ZG4 接收器后刷新。");
            var receiver = ReadInfo(ReadReceiver);
            var name = Read(0x07, ReadReceiver);
            var receiverName = name == null ? null : Encoding.UTF8.GetString(name).Split('\0', 2)[0].Trim();
            bool? dockConnected = Read(0x09, ReadReceiver) switch { [0, ..] => false, [1, ..] => true, _ => null };
            var light = dockConnected == true ? ReadLighting() : null;
            bool online = HeadsetOnline();
            return new(receiver, receiverName, dockConnected, light,
                online ? ReadInfo(ReadProperty) : null, online ? ReadAudio() : null,
                online ? ReadTimer() : null, online ? ReadEq() : null, online ? ReadDockIds() : null);
        }

        private int? ReadLevel(int command, int min, int max) =>
            Read(command) is [var value] && value >= min && value <= max ? value : null;

        // 0x1C 与 0x2C 的值表示声音是否开启，界面显示的是静音开关。
        private bool? ReadMuted(int command) => ReadLevel(command, 0, 1) switch { 0 => true, 1 => false, _ => null };

        private Audio ReadAudio() => new(Zg4Audio.Read(deviceId), ReadMuted(0x1C), ReadLevel(0x2D, 0, 3),
            ReadLevel(0x27, 0, 3), ReadMuted(0x2C), ReadLevel(0x22, 1, 16));

        public (Audio Actual, string[] Failed) ApplyAudio(Audio original, Audio requested)
        {
            if ((original.Windows.PlaybackVolume.HasValue && requested.Windows.PlaybackVolume is < 0 or > 100) ||
                (original.Windows.MicrophoneVolume.HasValue && requested.Windows.MicrophoneVolume is < 0 or > 100) ||
                (original.MicEffect.HasValue && requested.MicEffect is < 0 or > 3) ||
                (original.Surround.HasValue && requested.Surround is < 0 or > 3) ||
                (original.PromptVolume.HasValue && requested.PromptVolume is < 1 or > 16))
                throw new ArgumentOutOfRangeException(nameof(requested));
            RequireHeadset();
            var failed = new List<string>();
            var checks = new List<Action<Audio>>();
            void Change<T>(string label, Func<Audio, T?> field, Func<T, bool> set) where T : struct
            {
                if (field(original) is not T old || field(requested) is not T value || old.Equals(value)) return;
                cancellation.ThrowIfCancellationRequested();
                bool acknowledged = set(value);
                checks.Add(actual =>
                {
                    if (!value.Equals(field(actual))) failed.Add(label);
                    else if (!acknowledged) AppLog.Warn("ZG4", $"{label} 未收到确认，读回一致");
                });
            }

            Change("耳机音量", a => a.Windows.PlaybackVolume, v => Zg4Audio.SetPlaybackVolume(deviceId, v));
            Change("耳机静音", a => a.Windows.PlaybackMuted, v => Zg4Audio.SetPlaybackMuted(deviceId, v));
            Change("麦克风音量", a => a.Windows.MicrophoneVolume, v => Zg4Audio.SetMicrophoneVolume(deviceId, v));
            Change("麦克风侦听", a => a.Windows.MicrophoneMonitor, v => Zg4Audio.SetMicrophoneMonitor(deviceId, v));
            Change("麦克风静音", a => a.MicrophoneMuted, v => Write(0x1C, [v ? (byte)0 : (byte)1]));
            Change("通话音效", a => a.MicEffect, v => Write(0x2D, [(byte)v]));
            Change("虚拟 7.1 环绕声", a => a.Surround, v => Write(0x27, [(byte)v]));
            Change("提示音静音", a => a.PromptMuted, v => Write(0x2C, [v ? (byte)0 : (byte)1]));
            Change("提示音音量", a => a.PromptVolume, v => Write(0x22, [(byte)v]));
            var actual = ReadAudio();
            // 某些固件约一秒后才回报新的提示音量，只补读一次。
            if (actual.PromptVolume.HasValue && original.PromptVolume.HasValue && requested.PromptVolume.HasValue &&
                requested.PromptVolume != original.PromptVolume && actual.PromptVolume != requested.PromptVolume)
                actual = actual with { PromptVolume = ReadLevel(0x22, 1, 16) };
            foreach (var check in checks) check(actual);
            return (actual, failed.ToArray());
        }

        private Timer? ReadTimer()
        {
            var data = Read(0x1F);
            if (data is not { Length: >= 4 }) return null;
            int minutes = BinaryPrimitives.ReadUInt16LittleEndian(data);
            return new Timer(minutes == 0 ? ushort.MaxValue : minutes, BinaryPrimitives.ReadUInt16LittleEndian(data.AsSpan(2)));
        }

        public Timer? ApplyTimer(int minutes)
        {
            if (minutes is not (5 or 10 or 15 or 30 or 60 or ushort.MaxValue))
                throw new ArgumentOutOfRangeException(nameof(minutes));
            RequireHeadset();
            byte[] data = new byte[2];
            BinaryPrimitives.WriteUInt16LittleEndian(data, (ushort)minutes);
            Write(0x1F, data);
            return ReadTimer();
        }

        private byte[]? ReadEq()
        {
            var data = Read(0x25);
            return Zg4Eq.Decode(data) == null ? null : data;
        }

        // 位置编号由耳机保存。即使底座离线也能读取，以便本地预设避开已占用的 ID。
        private byte[]? ReadDockIds() => Read(0x2E) is { Length: >= 6 } ids ? ids[..6] : null;

        private void RequireDock()
        {
            Identify(ReadReceiver);
            if (Read(0x09, ReadReceiver) is not [1, ..])
                throw new InvalidOperationException("请连接底座后刷新。");
        }

        // 耳机切换均衡器后约一秒内仍可能报告上一个预设。
        private void WaitForEq()
        {
            if (cancellation.WaitHandle.WaitOne(1000)) cancellation.ThrowIfCancellationRequested();
        }

        public bool ApplyEq(byte[] parameters)
        {
            if (Zg4Eq.Decode(parameters) == null) throw new InvalidOperationException("均衡器参数无效。");
            RequireHeadset();
            Write(0x25, parameters);
            WaitForEq();
            return ReadEq() is { } actual && actual.SequenceEqual(parameters);
        }

        public (byte[]? Ids, bool Confirmed) AssignSlot(int index, byte[] parameters, byte[] previousIds)
        {
            if (index is < 0 or > 5 || Zg4Eq.Decode(parameters) == null)
                throw new InvalidOperationException("底座位置或均衡器参数无效。");
            RequireHeadset();
            RequireDock();
            var ids = ReadDockIds();
            if (ids == null || !ids.SequenceEqual(previousIds))
                throw new InvalidOperationException("底座预设已变化或读取失败，请刷新后重新选择。");
            for (int i = 0; i < ids.Length; i++)
            {
                if (i != index && ids[i] == parameters[0])
                    throw new InvalidOperationException($"该预设已在位置 {i + 1}。请先在均衡器页另存为新预设。");
            }
            bool acknowledged = Write(0x2E, [(byte)index, .. parameters]);
            WaitForEq();
            var actual = ReadDockIds();
            // 0x2E 只能读回编号，原位覆盖必须额外确认收到 ACK。
            bool changed = ids[index] != parameters[0];
            ids[index] = parameters[0];
            return (actual, actual != null && actual.SequenceEqual(ids) && (acknowledged || changed));
        }

        private Lighting? ReadLighting() => Read(0x0A, ReadReceiver) switch
        {
            [<= 5, >= 1 and <= 10, _, _, _, _, ..] data => new(data[0], data[1], data[2], data[3], data[4], data[5]),
            _ => null
        };

        public Lighting? ApplyLighting(Lighting light)
        {
            if (light.Mode is < 0 or > 5 || light.Speed is < 1 or > 10 || light.Brightness is < 0 or > 255)
                throw new ArgumentOutOfRangeException(nameof(light));
            RequireDock();
            Write(0x0A, [(byte)light.Mode, (byte)light.Speed, (byte)light.Brightness,
                light.Red, light.Green, light.Blue], WriteReceiver);
            return ReadLighting();
        }

        public bool Reset(ResetAction action)
        {
            RequireHeadset();
            if (action == ResetAction.Unbind) Identify(ReadReceiver);
            return action switch
            {
                ResetAction.RestoreDefaults => Write(0x01, []),
                ResetAction.FactoryReset => Write(0x02, []),
                ResetAction.Unbind => Write(0xCD, [], WriteReceiver),
                _ => throw new ArgumentOutOfRangeException(nameof(action))
            };
        }
    }
}
