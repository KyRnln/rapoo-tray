using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using BatteryMonitor.Services;

namespace BatteryMonitor.Models
{
    internal sealed class F2Performance
    {
        public const int MaxStages = 6;
        private const int DpiBase = 6912;
        private const int StageSize = 6;
        private const int ColorBase = 44;
        private const int ColorSize = 4;
        public static readonly int[] PollingRates = [125, 250, 500, 1000, 2000, 4000, 8000];
        private static readonly int[] PollingCodes = [8, 4, 2, 1, 16, 32, 64];
        public static readonly int[] DebounceTimes = [0, 1, 2, 4, 8, 10, 15, 20];
        public static readonly int[] SleepTimes = [10, 30, 60, 120, 300, 600, 900];

        public int StageCount { get; set; }
        public int CurrentStage { get; set; }
        public int[] DpiX { get; private set; } = new int[MaxStages];
        public int[] DpiY { get; private set; } = new int[MaxStages];
        public int?[] Colors { get; private set; } = new int?[MaxStages];
        public int? PollingHz { get; set; }
        public int? LodTenths { get; set; }
        public int? DebounceMs { get; set; }
        public int? WheelDebounceMs { get; set; }
        public int? SleepSeconds { get; set; }
        public int? SensorMode { get; set; }
        public int? AngleDegrees { get; set; }
        public bool? AngleEnabled { get; set; }
        public bool? MotionSync { get; set; }
        public bool? AngleSnap { get; set; }
        public bool? RippleControl { get; set; }
        public bool? Fps20K { get; set; }

        // 未启用的档位也保留原始字节，新增档位时用于比较和回滚。
        private byte[] _dpiBytes;

        private F2Performance(byte[] dpiBytes) => _dpiBytes = dpiBytes;

        public F2Performance Copy()
        {
            var copy = (F2Performance)MemberwiseClone();
            copy.DpiX = (int[])DpiX.Clone();
            copy.DpiY = (int[])DpiY.Clone();
            copy.Colors = (int?[])Colors.Clone();
            copy._dpiBytes = (byte[])_dpiBytes.Clone();
            return copy;
        }

        private static int? ReadPair(byte[] data, int offset) =>
            ((data[offset] + data[offset + 1]) & 255) == 0x55 ? data[offset] : null;

        private static bool? ReadFlag(byte[] data, int offset) => ReadPair(data, offset) switch
        {
            0 => false,
            1 => true,
            _ => null
        };

        private static int? Option(int? value, int[] choices) =>
            value is int number && Array.IndexOf(choices, number) >= 0 ? number : null;

        public static F2Performance Read(F2Device device)
        {
            var header = device.Read(0, 6);
            if (ReadPair(header, 2) is not int count || count is < 1 or > MaxStages ||
                ReadPair(header, 4) is not int current || current >= count)
                throw new InvalidOperationException("无法确认 DPI 档位数量或当前档位，请刷新后重试。");

            int pollingIndex = Array.IndexOf(PollingCodes, ReadPair(header, 0) ?? -1);
            int? lod = ReadPair(device.Read(10, 2), 0);
            var colors = device.Read(ColorBase, ColorSize * MaxStages);
            var timing = device.Read(169, 10);
            var sensor = device.Read(185, 8);
            var wheel = device.Read(225, 4);
            int? wheelMs = ReadPair(wheel, 2);
            int? mode = ReadPair(sensor, 0);
            int? angle = ReadPair(sensor, 4);
            if (angle >= 128) angle -= 256;
            bool? angleEnabled = ReadFlag(sensor, 6);
            bool hasAngle = angle is >= -30 and <= 30 && angleEnabled.HasValue;

            var settings = new F2Performance(device.Read(DpiBase, StageSize * MaxStages))
            {
                StageCount = count,
                CurrentStage = current,
                PollingHz = pollingIndex >= 0 ? PollingRates[pollingIndex] : null,
                LodTenths = lod is >= 1 and <= 11 ? lod + 6 : null,
                DebounceMs = Option(ReadPair(timing, 0), DebounceTimes),
                MotionSync = ReadFlag(timing, 2),
                SleepSeconds = Option(ReadPair(timing, 4) * 10, SleepTimes),
                AngleSnap = ReadFlag(timing, 6),
                RippleControl = ReadFlag(timing, 8),
                SensorMode = mode is 0 or 2 ? mode : null,
                AngleDegrees = hasAngle ? angle : null,
                AngleEnabled = hasAngle ? angleEnabled : null,
                Fps20K = ReadFlag(wheel, 0),
                WheelDebounceMs = wheelMs is >= 10 and <= 100 ? wheelMs : null
            };

            Array.Fill(settings.DpiX, 800);
            Array.Fill(settings.DpiY, 800);
            for (int i = 0; i < MaxStages; i++)
            {
                var color = colors.AsSpan(i * ColorSize, ColorSize);
                if (Checksum(color[..3]) == color[3])
                    settings.Colors[i] = (color[0] << 16) | (color[1] << 8) | color[2];
            }
            for (int i = 0; i < count; i++)
            {
                var stage = settings._dpiBytes.AsSpan(i * StageSize, StageSize);
                int x = DecodeAxis(stage, stage[4] & 15);
                int y = DecodeAxis(stage[2..], stage[4] >> 4);
                if (Checksum(stage[..5]) != stage[5] || !IsValidDpi(x) || !IsValidDpi(y))
                    throw new InvalidOperationException($"第 {i + 1} 档 DPI 数据无效，请刷新后重试。");
                settings.DpiX[i] = x;
                settings.DpiY[i] = y;
            }
            return settings;
        }

        public static bool IsValidDpi(int value) =>
            value is >= 1 and <= 50000 && (value <= 42000 || value % 2 == 0);

        private static int DecodeAxis(ReadOnlySpan<byte> data, int flags)
        {
            int raw = BinaryPrimitives.ReadUInt16LittleEndian(data) | ((flags >> 2) << 16);
            int dpi = raw + 1;
            if ((flags & 1) != 0) dpi *= 2;
            if ((flags & 2) != 0) dpi *= 2;
            return dpi;
        }

        private static byte Checksum(ReadOnlySpan<byte> data)
        {
            int result = 0x55;
            foreach (byte value in data) result -= value;
            return unchecked((byte)result);
        }

        private byte[] EncodeStage(int index)
        {
            int x = DpiX[index];
            int y = DpiY[index];
            if (!IsValidDpi(x) || !IsValidDpi(y))
                throw new InvalidOperationException($"第 {index + 1} 档 DPI 应在 1 到 50000 之间，超过 42000 时请使用偶数。");

            // 3955 的 X、Y 各有独立的倍增标志，分别位于第 5 字节的低、高半字节。
            byte[] data = new byte[StageSize];
            BinaryPrimitives.WriteUInt16LittleEndian(data, (ushort)((x > 42000 ? x / 2 : x) - 1));
            BinaryPrimitives.WriteUInt16LittleEndian(data.AsSpan(2), (ushort)((y > 42000 ? y / 2 : y) - 1));
            data[4] = (byte)((x > 42000 ? 1 : 0) | (y > 42000 ? 16 : 0));
            data[5] = Checksum(data.AsSpan(0, 5));
            return data;
        }

        private static byte[] EncodeColor(int? color)
        {
            if (color is not int rgb || rgb is < 0 or > 0xFFFFFF)
                throw new InvalidOperationException("DPI 档位颜色无效，请刷新后重新选择。");
            byte[] data = [(byte)(rgb >> 16), (byte)((rgb >> 8) & 255), (byte)(rgb & 255), 0];
            data[3] = Checksum(data.AsSpan(0, 3));
            return data;
        }

        private sealed record Change(int Address, byte[] Before, byte[] After)
        {
            public void Write(F2Device device, bool rollback = false)
            {
                byte[] expected = rollback ? After : Before;
                byte[] value = rollback ? Before : After;
                if (Address == 2 && value[0] < expected[0])
                {
                    // 修改过程中也可能按下实体 DPI 键，回滚时同样不能移除当前档。
                    var selection = device.Read(2, 4);
                    if (ReadPair(selection, 2) is not int current || current >= value[0])
                        throw new InvalidOperationException("当前 DPI 档位已变化，请刷新后重新选择。");
                }
                device.Write(Address, expected, value);
            }
        }

        private static byte[] Pair(int value) => [unchecked((byte)value), unchecked((byte)(0x55 - value))];
        private static int? Flag(bool? value) => value.HasValue ? Convert.ToInt32(value.Value) : null;
        private static int? RateCode(int? hz) => hz.HasValue ? PollingCodes[Array.IndexOf(PollingRates, hz.Value)] : null;

        private List<Change> GetChanges(F2Performance original)
        {
            if (StageCount is < 1 or > MaxStages || CurrentStage < 0 || CurrentStage >= StageCount)
                throw new InvalidOperationException("请选择有效的 DPI 档位。");
            if (PollingHz != Option(PollingHz, PollingRates) || SleepSeconds != Option(SleepSeconds, SleepTimes) ||
                DebounceMs != Option(DebounceMs, DebounceTimes) || WheelDebounceMs is < 10 or > 100 ||
                LodTenths is < 7 or > 17 || AngleDegrees is < -30 or > 30 || SensorMode is not (null or 0 or 2))
                throw new InvalidOperationException("性能参数超出 F2 TURBO+ 支持的范围。");

            var changes = new List<Change>();
            void Add(int address, int? before, int? after)
            {
                if (before == after) return;
                if (!before.HasValue || !after.HasValue)
                    throw new InvalidOperationException("部分性能参数不可用，请刷新后重试。");
                changes.Add(new Change(address, Pair(before.Value), Pair(after.Value)));
            }

            for (int i = 0; i < StageCount; i++)
            {
                if (Colors[i] != original.Colors[i])
                    changes.Add(new Change(ColorBase + i * ColorSize, EncodeColor(original.Colors[i]), EncodeColor(Colors[i])));
                if (i < original.StageCount && DpiX[i] == original.DpiX[i] && DpiY[i] == original.DpiY[i]) continue;
                int offset = i * StageSize;
                byte[] before = original._dpiBytes.AsSpan(offset, StageSize).ToArray();
                byte[] after = EncodeStage(i);
                if (!before.AsSpan().SequenceEqual(after)) changes.Add(new Change(DpiBase + offset, before, after));
            }

            // 扩容时先初始化新增档再切换，缩容时先把当前档移入保留范围。
            if (StageCount > original.StageCount) Add(2, original.StageCount, StageCount);
            Add(4, original.CurrentStage, CurrentStage);
            if (StageCount < original.StageCount) Add(2, original.StageCount, StageCount);
            Add(10, original.LodTenths - 6, LodTenths - 6);
            Add(169, original.DebounceMs, DebounceMs);
            Add(171, Flag(original.MotionSync), Flag(MotionSync));
            Add(173, original.SleepSeconds / 10, SleepSeconds / 10);
            Add(175, Flag(original.AngleSnap), Flag(AngleSnap));
            Add(177, Flag(original.RippleControl), Flag(RippleControl));
            Add(185, original.SensorMode, SensorMode);
            Add(189, original.AngleDegrees, AngleDegrees);
            Add(191, Flag(original.AngleEnabled), Flag(AngleEnabled));
            Add(225, Flag(original.Fps20K), Flag(Fps20K));
            Add(227, original.WheelDebounceMs, WheelDebounceMs);
            Add(0, RateCode(original.PollingHz), RateCode(PollingHz));
            return changes;
        }

        public void Apply(F2Device device, F2Performance original)
        {
            var changes = GetChanges(original);
            if (StageCount != original.StageCount || CurrentStage != original.CurrentStage)
            {
                var selection = device.Read(2, 4);
                if (ReadPair(selection, 0) != original.StageCount || ReadPair(selection, 2) != original.CurrentStage)
                    throw new InvalidOperationException("鼠标当前档位已变化，请刷新后重试。");
            }

            device.ApplyChanges(changes, (change, rollback) => change.Write(device, rollback));
        }
    }
}
