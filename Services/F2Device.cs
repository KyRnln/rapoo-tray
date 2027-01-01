using System;
using System.Collections.Generic;
using System.Threading;
using BatteryMonitor.Models;

namespace BatteryMonitor.Services;

internal sealed class F2Device(string id, CancellationToken cancellation)
{
    internal sealed record Identity(int Mid, int Type);
    internal sealed record Settings(Identity Model, int? Profile, int? Radio, string? Version,
        string? ReceiverVersion, F2Performance? Performance, F2Bindings? Bindings);

    private int? _profile;
    private bool _writing;

    private int Exchange(int command, int address, byte[] data, int count, bool retry = false)
    {
        if (!_writing) cancellation.ThrowIfCancellationRequested();
        int result = NativeCore.RapooCore_F2Exchange(id, command, address, data, count);
        if (result == -2 && retry)
        {
            if (!_writing) cancellation.ThrowIfCancellationRequested();
            result = NativeCore.RapooCore_F2Exchange(id, command, address, data, count);
        }
        if (result == -1) throw new InvalidOperationException("鼠标已断开，请重新连接后刷新。");
        if (result == -4) throw new InvalidOperationException("设备不支持此操作，请检查连接方式。");
        return result;
    }

    internal byte[] Read(int address, int count)
    {
        var result = new byte[count];
        for (int offset = 0; offset < count; offset += 10)
        {
            var part = new byte[10];
            int length = Math.Min(10, count - offset);
            if (Exchange(8, address + offset, part, length, retry: true) != 0)
                throw new InvalidOperationException("无法读取鼠标设置，请唤醒鼠标后刷新。");
            Array.Copy(part, 0, result, offset, length);
        }
        return result;
    }

    internal void CheckProfile()
    {
        if (_profile.HasValue && Profile() != _profile)
            throw new InvalidOperationException("板载配置已变化，请刷新后重试。");
    }

    private void WritePart(int address, byte[] before, byte[] after, Action? checkBinding = null)
    {
        checkBinding?.Invoke();
        CheckProfile();
        if (!Read(address, before.Length).AsSpan().SequenceEqual(before))
            throw new InvalidOperationException("设备设置已变化，请刷新后再应用。");
        CheckProfile();
        // Even on a lost acknowledgement, only repeat the read, never the write.
        byte[] data = new byte[10];
        after.CopyTo(data, 0);
        int result = Exchange(7, address, data, after.Length);
        if (result == -3) throw new InvalidOperationException("当前固件不支持这项设置。");
        byte[]? observed = null;
        for (int attempt = 0; attempt < 3; attempt++)
        {
            if (attempt > 0) Wait(80);
            if (Exchange(8, address, data, after.Length) != 0) continue;
            CheckProfile();
            if (data.AsSpan(0, after.Length).SequenceEqual(after)) return;
            observed = data[..after.Length];
        }
        // If all verification replies were lost, reconcile once before rolling
        // back the earlier chunks. A late reply can confirm the current chunk.
        if (observed == null)
        {
            observed = Read(address, after.Length);
            CheckProfile();
            if (observed.AsSpan().SequenceEqual(after)) return;
        }
        if (observed.AsSpan().SequenceEqual(before))
            throw new InvalidOperationException("鼠标未保存更改，请刷新后重试。");
        if (checkBinding != null)
        {
            // Restore only an inactive sequence, and compare again in WritePart.
            checkBinding();
            WritePart(address, observed, before);
            throw new InvalidOperationException("按键数据校验失败，已撤销本次写入，请刷新后重试。");
        }
        throw new InvalidOperationException("未能核实写入结果，鼠标可能已保存部分更改，请刷新并检查设置。");
    }

    // Keep the whole edit together, including temporary unbinding, macro data and reactivation.
    internal void ApplyChanges<T>(IReadOnlyList<T> changes, Action<T, bool> write)
    {
        cancellation.ThrowIfCancellationRequested();
        int completed = 0;
        _writing = true;
        try
        {
            foreach (var change in changes)
            {
                write(change, false);
                completed++;
            }
        }
        catch (InvalidOperationException failure) when (completed > 0)
        {
            try
            {
                for (int i = completed - 1; i >= 0; i--) write(changes[i], true);
            }
            catch (InvalidOperationException rollback)
            {
                throw new InvalidOperationException("部分设置未能还原，请检查连接并刷新。", new AggregateException(failure, rollback));
            }
            throw;
        }
        finally
        {
            _writing = false;
        }
    }

    internal void Write(int address, byte[] expected, byte[] value, Action? checkBinding = null)
    {
        if (expected.Length != value.Length) throw new ArgumentException("设置长度不一致。");
        if (value.Length <= 10)
        {
            if (!expected.AsSpan().SequenceEqual(value)) WritePart(address, expected, value, checkBinding);
            return;
        }
        var completed = new Stack<(int Address, byte[] Before, byte[] After)>();
        try
        {
            if (!Read(address, expected.Length).AsSpan().SequenceEqual(expected))
                throw new InvalidOperationException("按键数据已变化，请刷新后再应用。");
            for (int offset = 0; offset < value.Length; offset += 10)
            {
                int end = Math.Min(offset + 10, value.Length);
                byte[] before = expected[offset..end];
                byte[] after = value[offset..end];
                if (before.AsSpan().SequenceEqual(after)) continue;
                WritePart(address + offset, before, after, checkBinding);
                completed.Push((address + offset, before, after));
            }
            if (!Read(address, value.Length).AsSpan().SequenceEqual(value))
                throw new InvalidOperationException("按键数据校验失败，请刷新后重试。");
            CheckProfile();
        }
        catch (InvalidOperationException failure)
        {
            try
            {
                while (completed.TryPop(out var part))
                {
                    checkBinding?.Invoke();
                    WritePart(part.Address, part.After, part.Before);
                }
            }
            catch (InvalidOperationException rollback)
            {
                throw new InvalidOperationException("写入中断，部分数据未能还原，请重新连接后刷新。", new AggregateException(failure, rollback));
            }
            throw;
        }
    }

    private void Wait(int milliseconds)
    {
        if (_writing) Thread.Sleep(milliseconds);
        else if (cancellation.WaitHandle.WaitOne(milliseconds)) cancellation.ThrowIfCancellationRequested();
    }

    private byte[]? Query(int command)
    {
        var data = new byte[10];
        return Exchange(command, 0, data, 0, retry: true) == 0 ? data : null;
    }

    internal Identity Identify()
    {
        var data = new byte[10];
        Random.Shared.NextBytes(data.AsSpan(0, 4));
        if (Exchange(1, 0, data, 8, retry: true) != 0 || data[4] != 118 || data[5] is < 71 or > 74)
            throw new InvalidOperationException("未能确认蜻蜓 F2 TURBO+ 型号，请检查连接后刷新。");
        return new(data[5], data[6]);
    }

    private int? Profile()
    {
        var data = new byte[10];
        int result = Exchange(0x0E, 0, data, 0, retry: true);
        if (result == -3) return null;
        if (result != 0 || data[0] > 3) throw new InvalidOperationException("无法确认当前板载配置，请刷新。");
        return data[0];
    }

    private int? Radio() => Query(0x17) is [<= 1, ..] data ? data[0] : null;
    private string? Version(int command) => Query(command) is [var major, var minor, ..] ? $"V{major}{minor:X2}" : null;

    private bool Online() => Query(3) switch
    {
        [0, ..] => false,
        [1, ..] => true,
        _ => throw new InvalidOperationException("无法确认鼠标在线状态，请检查连接后刷新。")
    };

    internal Settings ReadSettings(bool wired)
    {
        var model = Identify();
        if (model.Type != (wired ? 3 : 5))
            throw new InvalidOperationException("连接方式与 F2 TURBO+ 接口不符，请重新连接后刷新。");
        string? receiver = wired ? null : Version(0x1D);
        if (!Online()) return new(model, null, null, null, receiver, null, null);
        Exchange(2, 0, [1, 0, 0, 0, 0, 0, 0, 0, 0, 0], 1);
        var profile = Profile();
        var performance = F2Performance.Read(this);
        var bindings = F2Bindings.Read(this);
        if (Profile() != profile)
            throw new InvalidOperationException("板载配置已切换，请刷新后重试。");
        return new(model, profile, wired ? null : Radio(), Version(0x12), receiver, performance, bindings);
    }

    internal void Check(Settings previous)
    {
        var model = Identify();
        if (!Online()) throw new InvalidOperationException("鼠标已离线，请唤醒鼠标后再应用。");
        if (model != previous.Model || Profile() != previous.Profile)
            throw new InvalidOperationException("鼠标或板载配置已变化，请刷新后再应用。");
        _profile = previous.Profile;
    }

    internal void SetProfile(int value)
    {
        if (value is < 0 or > 3) throw new ArgumentOutOfRangeException(nameof(value));
        Exchange(0x0F, 0, [(byte)value, 0, 0, 0, 0, 0, 0, 0, 0, 0], 1);
        Wait(1000);
        if (Profile() != value) throw new InvalidOperationException("板载配置切换失败，请刷新。");
    }

    internal void SetRadio(int value)
    {
        if (value is < 0 or > 1) throw new ArgumentOutOfRangeException(nameof(value));
        byte[] data = new byte[10];
        data[0] = (byte)value;
        Exchange(0x16, 0, data, 10);
        if (Radio() != value) throw new InvalidOperationException("未能确认无线射频策略，请刷新。");
    }

    internal void RestoreDefaults()
    {
        if (Exchange(9, 0, new byte[10], 0) != 0) throw new InvalidOperationException("未收到重置确认，请刷新检查。");
        Wait(1200);
    }

    internal void Pair(Identity previous)
    {
        if (Identify() != previous || previous.Type != 5)
            throw new InvalidOperationException("请拔下鼠标的 USB 线并确认 F2 TURBO+ 接收器已连接。");
        if (Exchange(5, 0, [0, 0, 118, 0, 0, 0, 0, 0, 0, 0], 3) != 0)
            throw new InvalidOperationException("接收器未确认配对请求，请刷新后检查。");
        for (int i = 0; i < 20; i++)
        {
            Wait(1000);
            var status = Query(6);
            if (status is [3, ..]) return;
            if (status is [2, ..]) break;
        }
        throw new InvalidOperationException("配对未完成，请检查鼠标电源和接收器后重新配对。");
    }
}
