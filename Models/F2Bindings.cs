using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.Linq;
using System.Text;
using BatteryMonitor.Services;

namespace BatteryMonitor.Models;

internal readonly record struct F2Key(byte Type, ushort Value);
internal readonly record struct F2Step(F2Key Key, bool Pressed, ushort Delay);
internal sealed record F2Macro(string Name, byte Repeat, F2Step[] Steps);

// Keep the original bytes, including assignments introduced by other firmware.
internal sealed class F2Binding(byte[] record, byte[] data)
{
    internal byte[] Record { get; } = record;
    internal byte[] Data { get; } = data;
    internal byte Type => Record[0];
    internal int Parameter => BinaryPrimitives.ReadUInt16BigEndian(Record.AsSpan(1));
    internal bool IsValid => Record[3] == Checksum(Record);
    internal bool IsLeft => IsValid && Type == 1 && Parameter == 0x100;
    internal bool Matches(F2Binding other) => Record.SequenceEqual(other.Record) && Data.SequenceEqual(other.Data);

    internal static F2Binding Function(byte type, int parameter, byte[]? payload = null)
    {
        byte[] bytes = [type, (byte)(parameter >> 8), (byte)parameter, 0];
        bytes[3] = Checksum(bytes);
        return new(bytes, payload ?? []);
    }

    private static byte Checksum(ReadOnlySpan<byte> bytes)
    {
        int value = 0x55;
        foreach (byte b in bytes[..^1]) value -= b;
        return (byte)value;
    }

    // Press modifiers in order and release all keys in reverse order.
    internal static F2Binding Shortcut(F2Key[] keys)
    {
        if (keys.Length is < 1 or > 5 || keys.Distinct().Count() != keys.Length)
            throw new InvalidOperationException("请选择 1 至 5 个不同的按键。");
        byte[] data = new byte[2 + keys.Length * 6];
        data[0] = (byte)(keys.Length * 2);
        for (int i = 0; i < data[0]; i++)
        {
            bool down = i < keys.Length;
            var key = keys[down ? i : data[0] - i - 1];
            int offset = 1 + i * 3;
            data[offset] = (byte)((down ? 0x80 : 0x40) | key.Type);
            BinaryPrimitives.WriteUInt16LittleEndian(data.AsSpan(offset + 1), key.Value);
        }
        data[^1] = Checksum(data);
        return Function(5, 0, data);
    }

    internal F2Key[]? GetShortcut()
    {
        if (Type != 5 || Parameter != 0 || Data.Length < 8 || Data[0] is < 2 or > 10 ||
            Data[0] % 2 != 0 || Data.Length != 2 + 3 * Data[0] || Data[^1] != Checksum(Data)) return null;
        var keys = new F2Key[Data[0] / 2];
        for (int i = 0; i < keys.Length; i++)
        {
            int down = 1 + 3 * i;
            int up = 1 + 3 * (Data[0] - 1 - i);
            if (Data[down] is < 0x80 or > 0x82 || Data[up] != Data[down] - 0x40 ||
                !Data.AsSpan(down + 1, 2).SequenceEqual(Data.AsSpan(up + 1, 2))) return null;
            keys[i] = new((byte)(Data[down] & 15), BinaryPrimitives.ReadUInt16LittleEndian(Data.AsSpan(down + 1)));
        }
        return keys;
    }

    // The name occupies 31 bytes. Only the count and the event stream are checksummed.
    internal static F2Binding Macro(int index, F2Macro macro)
    {
        var name = Encoding.UTF8.GetBytes(macro.Name);
        if (string.IsNullOrWhiteSpace(macro.Name) || name.Length > 30)
            throw new InvalidOperationException("请填写宏名称，最多 30 个 UTF-8 字节（约 10 个汉字）。");
        if (macro.Steps.Length is < 1 or > 70)
            throw new InvalidOperationException("一个宏需要 1 至 70 个动作。");
        if (macro.Repeat is 0 or 251 or 252)
            throw new InvalidOperationException("请设置 1 至 250 次执行次数或选择循环模式。");
        byte[] data = new byte[33 + 5 * macro.Steps.Length];
        data.AsSpan(1, 30).Fill(0xFF);
        data[0] = (byte)name.Length;
        name.CopyTo(data, 1);
        data[31] = (byte)macro.Steps.Length;
        int offset = 32;
        foreach (var step in macro.Steps)
        {
            data[offset] = (byte)((step.Pressed ? 0x80 : 0x40) | step.Key.Type);
            BinaryPrimitives.WriteUInt16LittleEndian(data.AsSpan(offset + 1), step.Key.Value);
            BinaryPrimitives.WriteUInt16BigEndian(data.AsSpan(offset + 3), step.Delay);
            offset += 5;
        }
        data[^1] = Checksum(data.AsSpan(31));
        return Function(6, (index << 8) | macro.Repeat, data);
    }

    internal F2Macro? GetMacro(int index)
    {
        if (Type != 6 || Record[1] != index || Record[2] is 0 or 251 or 252 || Data.Length < 38 ||
            Data[0] is < 1 or > 30 || Data[31] is < 1 or > 70 || Data.Length != 33 + Data[31] * 5 ||
            Data[^1] != Checksum(Data.AsSpan(31))) return null;
        var name = Encoding.UTF8.GetString(Data, 1, Data[0]);
        if (string.IsNullOrWhiteSpace(name) || !Encoding.UTF8.GetBytes(name).AsSpan().SequenceEqual(Data.AsSpan(1, Data[0])))
            return null;
        var steps = new F2Step[Data[31]];
        for (int i = 0; i < steps.Length; i++)
        {
            var bytes = Data.AsSpan(32 + 5 * i, 5);
            if ((bytes[0] & 0xF0) is not (0x80 or 0x40)) return null;
            var key = new F2Key((byte)(bytes[0] & 15), BinaryPrimitives.ReadUInt16LittleEndian(bytes[1..]));
            steps[i] = new(key, (bytes[0] & 0x80) != 0, BinaryPrimitives.ReadUInt16BigEndian(bytes[3..]));
        }
        return new(name, Record[2], steps);
    }
}

internal sealed class F2Bindings(F2Binding[] buttons)
{
    private const int Table = 96;
    internal const int Count = 6;
    internal F2Binding[] Buttons { get; } = buttons;

    private static int Slot(int index, byte type) => type == 5 ? 256 + 32 * index : 768 + 384 * index;

    public static F2Bindings Read(F2Device device)
    {
        var table = device.Read(Table, Count * 4);
        var buttons = new F2Binding[Count];
        for (int i = 0; i < Count; i++)
        {
            var record = table.AsSpan(i * 4, 4).ToArray();
            byte[] data = [];
            if (record[0] is 5 or 6)
            {
                int slot = Slot(i, record[0]);
                bool shortcut = record[0] == 5;
                data = device.Read(slot, shortcut ? 8 : 32);
                int length = shortcut ? 2 + 3 * data[0] : 33 + 5 * data[31];
                if (length > data.Length && length <= (shortcut ? 32 : 384))
                    data = [.. data, .. device.Read(slot + data.Length, length - data.Length)];
            }
            buttons[i] = new(record, data);
        }
        return new(buttons);
    }

    private sealed record Change(int Address, byte[] Before, byte[] After, Action? CheckBinding = null)
    {
        public void Write(F2Device device, bool undo)
        {
            byte[] expected = undo ? After : Before;
            byte[] value = undo ? Before : After;
            if (Address < Table + Count * 4 && new F2Binding(expected, []).IsLeft)
            {
                // Recheck the replacement left button, including during rollback.
                var table = device.Read(Table, Count * 4);
                if (!Enumerable.Range(0, Count).Any(i => Table + i * 4 != Address &&
                    new F2Binding(table.AsSpan(i * 4, 4).ToArray(), []).IsLeft))
                    throw new InvalidOperationException("请至少保留一个左键。");
            }
            device.Write(Address, expected, value, CheckBinding);
        }
    }

    public void Apply(F2Device device, F2Bindings original)
    {
        if (!Buttons.Any(b => b.IsLeft)) throw new InvalidOperationException("请至少保留一个左键。");
        var changes = new List<Change>();
        var table = device.Read(Table, Count * 4);
        if (!table.SequenceEqual(original.Buttons.SelectMany(b => b.Record))) throw Conflict();

        // Assign a replacement left button first. Check all active payloads being
        // edited before the first write, including the tail of a shortened macro.
        foreach (int i in Enumerable.Range(0, Count).OrderByDescending(i => Buttons[i].IsLeft))
        {
            var old = original.Buttons[i];
            var next = Buttons[i];
            if (old.Matches(next)) continue;
            int address = Table + 4 * i;
            var prior = old.Record;
            byte[] active = [];
            if (old.Data.Length > 0)
            {
                int length = old.Type == next.Type ? Math.Max(old.Data.Length, next.Data.Length) : old.Data.Length;
                active = device.Read(Slot(i, old.Type), length);
                if (!active.AsSpan().StartsWith(old.Data)) throw Conflict();
            }
            if (next.Data.Length > 0)
            {
                int slot = Slot(i, next.Type);
                var before = old.Type == next.Type ? active[..next.Data.Length] : device.Read(slot, next.Data.Length);
                if (!before.SequenceEqual(next.Data))
                {
                    if (old.Type == next.Type)
                    {
                        // Keep the mouse from playing a partially written in-use sequence.
                        var disabled = F2Binding.Function(0, 0).Record;
                        changes.Add(new(address, prior, disabled));
                        prior = disabled;
                    }
                    changes.Add(new(slot, before, next.Data, () =>
                    {
                        if (!device.Read(address, 4).SequenceEqual(prior)) throw Conflict();
                    }));
                }
            }
            if (!prior.SequenceEqual(next.Record)) changes.Add(new(address, prior, next.Record));
        }

        device.ApplyChanges(changes, (change, undo) =>
        {
            // Never reactivate a previous mapping if its data could not be restored.
            if (undo && change.Address < Table + Count * 4 && change.Before[0] is 5 or 6)
            {
                int index = (change.Address - Table) / 4;
                var old = original.Buttons[index];
                if (!device.Read(Slot(index, old.Type), old.Data.Length).SequenceEqual(old.Data)) throw Conflict();
            }
            change.Write(device, undo);
        });
    }

    private static InvalidOperationException Conflict() => new("鼠标的按键设置已改变，请刷新后重试。");
}
