using Ryujinx.Audio.Renderer.Common;
using Ryujinx.Audio.Renderer.Server.Splitter;
using Ryujinx.Audio.Renderer.Utils;
using System;
using System.Diagnostics;
using System.Runtime.CompilerServices;

namespace Ryujinx.Audio.Renderer.Server.Mix
{
    /// <summary>
    /// Mix context.
    /// </summary>
    public class MixContext
    {
        /// <summary>
        /// The total mix count.
        /// </summary>
        private uint _mixesCount;

        /// <summary>
        /// Storage for <see cref="MixInfo"/>.
        /// </summary>
        private Memory<MixInfo> _mixes;

        /// <summary>
        /// Storage of the sorted indices to <see cref="MixInfo"/>.
        /// </summary>
        private Memory<int> _sortedMixes;

        /// <summary>
        /// Graph state.
        /// </summary>
        public NodeStates NodeStates { get; }

        /// <summary>
        /// The instance of the adjacent matrix.
        /// </summary>
        public EdgeMatrix EdgeMatrix { get; }

        /// <summary>
        /// Create a new instance of <see cref="MixContext"/>.
        /// </summary>
        public MixContext()
        {
            NodeStates = new NodeStates();
            EdgeMatrix = new EdgeMatrix();
        }

        /// <summary>
        /// Initialize the <see cref="MixContext"/>.
        /// </summary>
        /// <param name="sortedMixes">The storage for sorted indices.</param>
        /// <param name="mixes">The storage of <see cref="MixInfo"/>.</param>
        /// <param name="nodeStatesWorkBuffer">The storage used for the <see cref="NodeStates"/>.</param>
        /// <param name="edgeMatrixWorkBuffer">The storage used for the <see cref="EdgeMatrix"/>.</param>
        public void Initialize(Memory<int> sortedMixes, Memory<MixInfo> mixes, Memory<byte> nodeStatesWorkBuffer, Memory<byte> edgeMatrixWorkBuffer)
        {
            _mixesCount = (uint)mixes.Length;
            _mixes = mixes;
            _sortedMixes = sortedMixes;

            if (!nodeStatesWorkBuffer.IsEmpty && !edgeMatrixWorkBuffer.IsEmpty)
            {
                NodeStates.Initialize(nodeStatesWorkBuffer, mixes.Length);
                EdgeMatrix.Initialize(edgeMatrixWorkBuffer, mixes.Length);
            }

            int sortedId = 0;
            for (int i = 0; i < _mixes.Length; i++)
            {
                SetSortedState(sortedId++, i);
            }
        }

        /// <summary>
        /// Associate the given <paramref name="targetIndex"/> to a given <paramref cref="id"/>.
        /// </summary>
        /// <param name="id">The sorted id.</param>
        /// <param name="targetIndex">The index to associate.</param>
        private void SetSortedState(int id, int targetIndex)
        {
            _sortedMixes.Span[id] = targetIndex;
        }

        /// <summary>
        /// Get a reference to the final <see cref="MixInfo"/>.
        /// </summary>
        /// <returns>A reference to the final <see cref="MixInfo"/>.</returns>
        public ref MixInfo GetFinalState()
        {
            return ref GetState(Constants.FinalMixId);
        }

        /// <summary>
        /// Get a reference to a <see cref="MixInfo"/> at the given <paramref name="id"/>.
        /// </summary>
        /// <param name="id">The index to use.</param>
        /// <returns>A reference to a <see cref="MixInfo"/> at the given <paramref name="id"/>.</returns>
        public ref MixInfo GetState(int id)
        {
            return ref SpanIOHelper.GetFromMemory(_mixes, id, _mixesCount);
        }

        /// <summary>
        /// Get a reference to a <see cref="MixInfo"/> at the given <paramref name="id"/> of the sorted mix info.
        /// </summary>
        /// <param name="id">The index to use.</param>
        /// <returns>A reference to a <see cref="MixInfo"/> at the given <paramref name="id"/>.</returns>
        public ref MixInfo GetSortedState(int id)
        {
            Debug.Assert(id >= 0 && id < _mixesCount);

            return ref GetState(_sortedMixes.Span[id]);
        }

        /// <summary>
        /// Get the total mix count.
        /// </summary>
        /// <returns>The total mix count.</returns>
        public uint GetCount()
        {
            return _mixesCount;
        }

        /// <summary>
        /// Update the internal distance from the final mix value of every <see cref="MixInfo"/>.
        /// </summary>
        private void UpdateDistancesFromFinalMix()
        {
            foreach (ref MixInfo mix in _mixes.Span)
            {
                mix.ClearDistanceFromFinalMix();
            }

            for (int i = 0; i < GetCount(); i++)
            {
                ref MixInfo mix = ref GetState(i);

                SetSortedState(i, i);

                if (mix.IsUsed)
                {
                    uint distance;

                    if (mix.MixId != Constants.FinalMixId)
                    {
                        int mixId = mix.MixId;

                        for (distance = 0; distance < GetCount(); distance++)
                        {
                            if (mixId == Constants.UnusedMixId)
                            {
                                distance = MixInfo.InvalidDistanceFromFinalMix;
                                break;
                            }

                            ref MixInfo distanceMix = ref GetState(mixId);

                            if (distanceMix.DistanceFromFinalMix != MixInfo.InvalidDistanceFromFinalMix)
                            {
                                distance = distanceMix.DistanceFromFinalMix + 1;
                                break;
                            }

                            mixId = distanceMix.DestinationMixId;

                            if (mixId == Constants.FinalMixId)
                            {
                                break;
                            }
                        }

                        if (distance > GetCount())
                        {
                            distance = MixInfo.InvalidDistanceFromFinalMix;
                        }
                    }
                    else
                    {
                        distance = MixInfo.InvalidDistanceFromFinalMix;
                    }

                    mix.DistanceFromFinalMix = distance;
                }
            }
        }

        /// <summary>
        /// Update the internal mix buffer offset of all <see cref="MixInfo"/>.
        /// </summary>
        private void UpdateMixBufferOffset()
        {
            uint offset = 0;

            foreach (ref MixInfo mix in _mixes.Span)
            {
                mix.BufferOffset = offset;

                offset += mix.BufferCount;
            }
        }

        // S2Arm (#12/#13 拆分 · 渲染拍不等 Update 的锁): 影子混音段→live 的整组落账(混音结构体、排序索引、邻接矩阵)。
        //   解析段(锁外)在影子 MixContext 上跑 UpdateMixes(含 Sort),落账段整组搬回;NodeStates 是 Sort 的内部
        //   草稿、只有游戏段用(影子自己的那份即可),不搬。混音字段没有拍写侧(CommandGenerator 只读),整拷
        internal void S2ACommitFrom(MixContext shadow)
        {
            S2ACopyMixes(shadow._mixes.Span, _mixes.Span);
            shadow._sortedMixes.Span.CopyTo(_sortedMixes.Span);
            shadow.EdgeMatrix.S2ACopyTo(EdgeMatrix);
        }

        // S2Arm (影子顺序表 · D-82F6 / D-NN9N,0.6.11 回归): MixInfo 的效果处理顺序表是裸指针(各指自己的工作缓冲)。原先整结构体
        //   拷贝把指针一起拷过去:影子混音指着 live 的表,锁外解析段的 MixInfo.Update(清表再按影子效果重填)直接改 live 的表,
        //   而渲染拍不等 Update 的锁、同时在读——新加效果的槽号先于 live 效果落账出现,GenerateEffects 读到 Invalid 槽抛异常;
        //   也会读到清到一半的表(-1 提前截断,这一拍本混音的效果不出)。拷完结构体换回目的端自己的缓冲,只拷表的内容
        private static void S2ACopyMixes(ReadOnlySpan<MixInfo> source, Span<MixInfo> destination)
        {
            for (int i = 0; i < source.Length; i++)
            {
                nint own = destination[i].S2AEffectOrderPointer;
                uint ownCount = destination[i].EffectProcessingOrderArrayMaxCount;

                destination[i] = source[i];
                destination[i].S2ABindEffectOrder(own, ownCount);

                Span<int> from = source[i].EffectProcessingOrderArray;
                Span<int> to = destination[i].EffectProcessingOrderArray;

                Debug.Assert(from.Length == to.Length);

                from[..Math.Min(from.Length, to.Length)].CopyTo(to);
            }
        }

        // S2Arm (影子顺序表): 影子混音各分一段自己的顺序表(固定对象堆,MixInfo 存的是裸指针,不能被 GC 搬走),长度同 live 对应混音。建影子时调一次
        internal void S2ABindOwnEffectOrders(MixContext live)
        {
            Span<MixInfo> mine = _mixes.Span;
            ReadOnlySpan<MixInfo> theirs = live._mixes.Span;
            int total = 0;

            for (int i = 0; i < theirs.Length; i++)
            {
                total += (int)theirs[i].EffectProcessingOrderArrayMaxCount;
            }

            _s2aEffectOrderStorage = GC.AllocateArray<int>(Math.Max(total, 1), pinned: true);

            int offset = 0;

            for (int i = 0; i < mine.Length && i < theirs.Length; i++)
            {
                uint count = theirs[i].EffectProcessingOrderArrayMaxCount;

                unsafe
                {
                    mine[i].S2ABindEffectOrder(count == 0 ? nint.Zero : (nint)Unsafe.AsPointer(ref _s2aEffectOrderStorage[offset]), count);
                }

                offset += (int)count;
            }
        }

        private int[] _s2aEffectOrderStorage;   // 影子混音的顺序表存储(S2ABindOwnEffectOrders;live 的表在工作缓冲里,不用这个)

        // S2Arm (#12/#13 拆分): 锁1 快照方向(live→影子):整组拷进影子,解析段在影子上跑混音段
        internal void S2ASnapshotTo(MixContext shadow)
        {
            S2ACopyMixes(_mixes.Span, shadow._mixes.Span);
            _sortedMixes.Span.CopyTo(shadow._sortedMixes.Span);
            EdgeMatrix.S2ACopyTo(shadow.EdgeMatrix);
        }

        /// <summary>
        /// Sort the mixes using distance from the final mix.
        /// </summary>
        public void Sort()
        {
            UpdateDistancesFromFinalMix();

            int[] sortedMixesTemp = _sortedMixes[..(int)GetCount()].ToArray();

            Array.Sort(sortedMixesTemp, (a, b) =>
            {
                ref MixInfo infoA = ref GetState(a);
                ref MixInfo infoB = ref GetState(b);

                return infoB.DistanceFromFinalMix.CompareTo(infoA.DistanceFromFinalMix);
            });

            sortedMixesTemp.AsSpan().CopyTo(_sortedMixes.Span);

            UpdateMixBufferOffset();
        }

        /// <summary>
        /// Sort the mixes and splitters using an adjacency matrix.
        /// </summary>
        /// <param name="splitterContext">The <see cref="SplitterContext"/> used.</param>
        /// <returns>Return true, if no errors in the graph were detected.</returns>
        public bool Sort(SplitterContext splitterContext)
        {
            if (splitterContext.UsingSplitter())
            {
                bool isValid = NodeStates.Sort(EdgeMatrix);

                if (isValid)
                {
                    ReadOnlySpan<int> sortedMixesIndex = NodeStates.GetTsortResult();

                    int id = 0;

                    for (int i = sortedMixesIndex.Length - 1; i >= 0; i--)
                    {
                        SetSortedState(id++, sortedMixesIndex[i]);
                    }

                    UpdateMixBufferOffset();
                }

                return isValid;
            }

            UpdateMixBufferOffset();

            return true;
        }
    }
}
