using System;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using Cavern;
using Cavern.Channels;
using Cavern.Format;
using Cavern.Format.Renderers;

namespace CavernCli
{
    internal static class Program
    {
        private const int FrameSizeAu = 1536;
        private const int DefaultRenderUpdateRate = 256;
        private const int BusCount = 12;
        private const float PackHeadroomScale = 0.5f; // -6 dB en int16: evita hard-clipping hasta +6 dBFS

        // Orden logico exacto de Monitor 360:
        // 0:L, 1:R, 2:C, 3:LFE, 4:Ls, 5:Rs, 6:Lb, 7:Rb, 8:TopL, 9:TopR, 10:Ltb, 11:Rtb
        private static readonly ReferenceChannel[] Monitor360Layout714 =
        {
            ReferenceChannel.FrontLeft,
            ReferenceChannel.FrontRight,
            ReferenceChannel.FrontCenter,
            ReferenceChannel.ScreenLFE,
            ReferenceChannel.SideLeft,
            ReferenceChannel.SideRight,
            ReferenceChannel.RearLeft,
            ReferenceChannel.RearRight,
            ReferenceChannel.TopFrontLeft,
            ReferenceChannel.TopFrontRight,
            ReferenceChannel.TopRearLeft,
            ReferenceChannel.TopRearRight
        };

        private static void ConfigureCleanListener(Listener listener)
        {
            Listener.HeadphoneVirtualizer = false;
            Listener.ReplaceChannels(ChannelPrototype.ToLayoutAlternative(Monitor360Layout714));

            var tListener = typeof(Listener);
            var propQuality = tListener.GetProperty("AudioQuality");
            if (propQuality != null && propQuality.CanWrite)
            {
                object target = propQuality.GetSetMethod().IsStatic ? null : listener;
                propQuality.SetValue(target, Enum.Parse(propQuality.PropertyType, "Perfect"));
            }
            foreach (string boolOff in new[] { "Cavernize", "MatrixUpmixing", "LimiterOnly" })
            {
                var p = tListener.GetProperty(boolOff);
                if (p != null && p.CanWrite && p.PropertyType == typeof(bool))
                {
                    object target = p.GetSetMethod().IsStatic ? null : listener;
                    p.SetValue(target, false);
                }
            }
            var propNorm = tListener.GetProperty("Normalizer");
            if (propNorm != null && propNorm.CanWrite)
            {
                object target = propNorm.GetSetMethod().IsStatic ? null : listener;
                if (propNorm.PropertyType == typeof(float)) propNorm.SetValue(target, 0.0f);
                else if (propNorm.PropertyType == typeof(bool)) propNorm.SetValue(target, false);
            }
        }

        private static int Main(string[] args)
        {
            if (args.Length < 1)
            {
                Console.Error.WriteLine("Uso: CavernCli <archivo> [--probe | --bench | --pipe] [--skip-samples N] [--max-samples M]");
                return 2;
            }

            string inputPath = args[0];
            string mode = "--probe";
            long skipSamples = 0;
            long maxSamples = -1;
            int renderUpdateRate = DefaultRenderUpdateRate;

            for (int i = 1; i < args.Length; i++)
            {
                if (args[i] == "--probe" || args[i] == "--bench" || args[i] == "--pipe" ||
                    args[i] == "--probe-oamd" || args[i] == "--pipe-objects" ||
                    args[i] == "--bench-objects" || args[i] == "--inspect-objects")
                {
                    mode = args[i];
                }
                else if ((args[i] == "--skip-samples" || args[i] == "--start-sample") && i + 1 < args.Length)
                {
                    long.TryParse(args[++i], out skipSamples);
                }
                else if (args[i] == "--max-samples" && i + 1 < args.Length)
                {
                    long.TryParse(args[++i], out maxSamples);
                }
                else if (args[i] == "--update-rate" && i + 1 < args.Length)
                {
                    if (int.TryParse(args[++i], out int ur) && ur >= 64 && ur <= 4096)
                        renderUpdateRate = ur;
                }
            }

            if (!File.Exists(inputPath))
            {
                Console.Error.WriteLine("Error: No se encuentra el archivo: " + inputPath);
                return 3;
            }

            try
            {
                Listener listener = new Listener
                {
                    SampleRate = 48000,
                    UpdateRate = renderUpdateRate,
                    LFESeparation = true,
                    DirectLFE = true,
                    Volume = 1.0f,
                    LFEVolume = 1.0f
                };
                ConfigureCleanListener(listener);

                using AudioReader reader = AudioReader.Open(inputPath);
                reader.ReadHeader();

                int sampleRate = reader.SampleRate > 0 ? reader.SampleRate : 48000;
                long readerLength = reader.Length;
                listener.SampleRate = sampleRate;

                Renderer renderer = reader.GetRenderer();
                foreach (Source src in renderer.Objects)
                {
                    listener.AttachSource(src);
                }

                if (mode == "--probe")
                {
                    double durSec = (double)readerLength / sampleRate;
                    Console.WriteLine($"Archivo      : {Path.GetFileName(inputPath)}");
                    Console.WriteLine($"SampleRate   : {sampleRate} Hz | UpdateRate: {renderUpdateRate}");
                    Console.WriteLine($"TotalSamples : {readerLength} ({durSec:F2} s)");
                    Console.WriteLine($"Objetos      : {renderer.Objects.Count}");
                    Console.WriteLine($"LFESeparation: {listener.LFESeparation} | DirectLFE: {listener.DirectLFE}");
                    return 0;
                }

                if (mode == "--probe-oamd")
                {
                    long scanSamples = (maxSamples > 0)
                        ? Math.Min(maxSamples, readerLength)
                        : Math.Min(readerLength, (long)sampleRate * 30L); // Escanea los primeros 30 s por defecto

                    int objCount = renderer.Objects.Count;
                    float[] maxSize = new float[objCount];
                    int[] nonZeroFrames = new int[objCount];
                    long scanned = 0;
                    int frameIdx = 0;
                    bool printedSampleFrame = false;

                    while (scanned < scanSamples)
                    {
                        float[] blk = listener.Render();
                        int blkFrames = blk.Length / BusCount;
                        if (blkFrames <= 0) break;

                        bool anyNonZeroThisFrame = false;
                        for (int i = 0; i < objCount; i++)
                        {
                            Source s = renderer.Objects[i];
                            float sz = s.Size;
                            if (sz > maxSize[i]) maxSize[i] = sz;
                            if (sz > 0.001f)
                            {
                                nonZeroFrames[i]++;
                                anyNonZeroThisFrame = true;
                            }
                        }

                        if (anyNonZeroThisFrame && !printedSampleFrame && frameIdx >= 10)
                        {
                            printedSampleFrame = true;
                            double tSec = (double)scanned / sampleRate;
                            Console.WriteLine($"--- Muestra con Size > 0 en t={tSec:F2}s (bloque {frameIdx}) ---");
                            for (int i = 0; i < objCount; i++)
                            {
                                Source s = renderer.Objects[i];
                                Console.WriteLine($"  Obj {i:D2} (LFE={s.LFE,-5}): Pos=({s.Position.X,+6:F2}, {s.Position.Y,+6:F2}, {s.Position.Z,+6:F2}) | Size={s.Size:F3}");
                            }
                        }

                        scanned += blkFrames;
                        frameIdx++;
                    }

                    Console.WriteLine($"\nResumen OAMD ({(double)scanned / sampleRate:F2} s analizados, {frameIdx} bloques):");
                    for (int i = 0; i < objCount; i++)
                    {
                        Console.WriteLine($"  Obj {i:D2} (LFE={renderer.Objects[i].LFE,-5}): MaxSize={maxSize[i]:F3} | Bloques con Size>0: {nonZeroFrames[i]}/{frameIdx}");
                    }
                    return 0;
                }
                if (mode == "--inspect-objects")
                {
                    var flags = System.Reflection.BindingFlags.Instance | System.Reflection.BindingFlags.Static |
                                System.Reflection.BindingFlags.Public | System.Reflection.BindingFlags.NonPublic;

                    var propEnv = typeof(Listener).GetProperty("EnvironmentSize", flags);
                    var fldEnv = typeof(Listener).GetField("EnvironmentSize", flags);
                    object envVal = propEnv != null ? propEnv.GetValue(propEnv.GetGetMethod(true).IsStatic ? null : listener)
                                  : (fldEnv != null ? fldEnv.GetValue(fldEnv.IsStatic ? null : listener) : "N/A");
                    Console.WriteLine($"Listener.EnvironmentSize = {envVal}");

                    // Avanzar hasta un bloque con señal real (> -26 dBFS) dentro de los primeros 15 s
                    long scanned = 0;
                    long maxScan = (long)sampleRate * 15L;
                    float mixPeak = 0f;
                    while (scanned < maxScan)
                    {
                        float[] mixBlk = listener.Render();
                        int blkFrames = mixBlk.Length / BusCount;
                        if (blkFrames <= 0) break;
                        mixPeak = 0f;
                        for (int i = 0; i < mixBlk.Length; i++)
                        {
                            float a = MathF.Abs(mixBlk[i]);
                            if (a > mixPeak) mixPeak = a;
                        }
                        scanned += blkFrames;
                        if (mixPeak > 0.05f && scanned > sampleRate) break;
                    }
                    Console.WriteLine($"Bloque activo encontrado en t={(double)scanned / sampleRate:F2}s (mixPeak={mixPeak:F3})");

                    static void InspectObject(string label, object obj)
                    {
                        if (obj == null) return;
                        Console.WriteLine($"\n=== Inspeccion de {label} ({obj.GetType().FullName}) ===");
                        var bf = System.Reflection.BindingFlags.Instance | System.Reflection.BindingFlags.Public |
                                 System.Reflection.BindingFlags.NonPublic | System.Reflection.BindingFlags.DeclaredOnly;
                        for (Type t = obj.GetType(); t != null && t != typeof(object); t = t.BaseType)
                        {
                            foreach (var f in t.GetFields(bf))
                            {
                                object v = null;
                                try { v = f.GetValue(obj); } catch { continue; }
                                PrintMember(t.Name, "Field", f.Name, f.FieldType, v);
                            }
                            foreach (var p in t.GetProperties(bf))
                            {
                                if (p.GetIndexParameters().Length > 0 || !p.CanRead) continue;
                                object v = null;
                                try { v = p.GetValue(obj); } catch { continue; }
                                PrintMember(t.Name, "Prop ", p.Name, p.PropertyType, v);
                            }
                        }
                    }

                    static void PrintMember(string owner, string kind, string name, Type declaredType, object val)
                    {
                        if (val is float[] fa)
                        {
                            float pk = 0f;
                            for (int i = 0; i < fa.Length; i++) { float a = MathF.Abs(fa[i]); if (a > pk) pk = a; }
                            Console.WriteLine($"  [{owner}] {kind} {name} : float[{fa.Length}] -> Peak={pk:F4}");
                        }
                        else if (val is float[][] faa)
                        {
                            float pk0 = 0f, pk1 = 0f, pkAll = 0f;
                            for (int r = 0; r < faa.Length; r++)
                            {
                                if (faa[r] == null) continue;
                                for (int i = 0; i < faa[r].Length; i++)
                                {
                                    float a = MathF.Abs(faa[r][i]);
                                    if (a > pkAll) pkAll = a;
                                    if (r == 0 && a > pk0) pk0 = a;
                                    if (r == 1 && a > pk1) pk1 = a;
                                }
                            }
                            int innerLen = (faa.Length > 0 && faa[0] != null) ? faa[0].Length : 0;
                            Console.WriteLine($"  [{owner}] {kind} {name} : float[{faa.Length}][{innerLen}] -> PeakAll={pkAll:F4} (r0={pk0:F4}, r1={pk1:F4})");
                        }
                        else if (name.Contains("Render", StringComparison.OrdinalIgnoreCase) ||
                                 name.Contains("Sample", StringComparison.OrdinalIgnoreCase) ||
                                 name.Contains("Clip", StringComparison.OrdinalIgnoreCase))
                        {
                            Console.WriteLine($"  [{owner}] {kind} {name} : {declaredType.Name} -> {(val == null ? "null" : val.GetType().Name)}");
                        }
                    }

                    InspectObject("Renderer", renderer);
                    if (renderer.Objects.Count > 1)
                    {
                        InspectObject("Source[1]", renderer.Objects[1]);
                        if (renderer.Objects[1].Clip != null)
                            InspectObject("Source[1].Clip", renderer.Objects[1].Clip);
                    }
                    return 0;
                }
if (mode == "--pipe-objects" || mode == "--bench-objects")
                {
                    int objCount = renderer.Objects.Count;
                    var flagsInst = System.Reflection.BindingFlags.Instance |
                                    System.Reflection.BindingFlags.Public |
                                    System.Reflection.BindingFlags.NonPublic;
                    var flagsAll = flagsInst | System.Reflection.BindingFlags.Static;

                    var fldObjSamples = typeof(Renderer).GetField("objectSamples", flagsInst);
                    if (fldObjSamples == null)
                    {
                        Console.Error.WriteLine("Error: No se encontro el campo interno Renderer.objectSamples.");
                        return 4;
                    }

                    // Invocar Renderer.Update(int) directamente para omitir el mezclador 7.1.4 de Listener
                    var mUpdate = renderer.GetType().GetMethod("Update", flagsInst, null, new[] { typeof(int) }, null);
                    Action<int> fastUpdate = (mUpdate != null && mUpdate.ReturnType == typeof(void))
                        ? (Action<int>)Delegate.CreateDelegate(typeof(Action<int>), renderer, mUpdate)
                        : null;

                    int AdvanceBlock()
                    {
                        if (fastUpdate != null)
                        {
                            fastUpdate(renderUpdateRate);
                            return renderUpdateRate;
                        }
                        float[] mixBlk = listener.Render();
                        return mixBlk.Length / BusCount;
                    }

                    // Leer dimensiones reales del cubo virtual de Cavern (<10, 7.071068, 10>)
                    float envX = 10.0f, envY = 7.071068f, envZ = 10.0f;
                    var propEnv = typeof(Listener).GetProperty("EnvironmentSize", flagsAll);
                    var fldEnv  = typeof(Listener).GetField("EnvironmentSize", flagsAll);
                    object envObj = propEnv != null
                        ? propEnv.GetValue(propEnv.GetGetMethod(true).IsStatic ? null : listener)
                        : (fldEnv != null ? fldEnv.GetValue(fldEnv.IsStatic ? null : listener) : null);
                    if (envObj is System.Numerics.Vector3 ev)
                    {
                        if (ev.X > 0.01f) envX = ev.X;
                        if (ev.Y > 0.01f) envY = ev.Y;
                        if (ev.Z > 0.01f) envZ = ev.Z;
                    }

                    long discardObj = Math.Max(0, skipSamples);
                    long remObj = (maxSamples > 0) ? maxSamples : Math.Max(0, readerLength - discardObj);

                    // Pre-decodificar el primer bloque ANTES de emitir cabecera para que OAMD pueble Source.LFE
                    Stopwatch swObj = Stopwatch.StartNew();
                    int prefetchedFrames = AdvanceBlock();
                    if (fastUpdate != null)
                    {
                        float[][] testSamples = fldObjSamples.GetValue(renderer) as float[][];
                        if (testSamples == null || testSamples.Length < objCount)
                        {
                            fastUpdate = null;
                            prefetchedFrames = listener.Render().Length / BusCount;
                        }
                    }
                    bool havePrefetched = (prefetchedFrames > 0);

                    Stream outObj = null;
                    if (mode == "--pipe-objects")
                    {
                        outObj = Console.OpenStandardOutput();
                        byte[] hdr = new byte[24];
                        BitConverter.GetBytes(0x4A424F43u).CopyTo(hdr, 0); // "COBJ"
                        BitConverter.GetBytes((uint)sampleRate).CopyTo(hdr, 4);
                        BitConverter.GetBytes((uint)objCount).CopyTo(hdr, 8);
                        BitConverter.GetBytes((uint)renderUpdateRate).CopyTo(hdr, 12);
                        BitConverter.GetBytes((ulong)remObj).CopyTo(hdr, 16);
                        outObj.Write(hdr, 0, hdr.Length);

                        byte[] lfeFlags = new byte[objCount];
                        for (int i = 0; i < objCount; i++)
                            lfeFlags[i] = renderer.Objects[i].LFE ? (byte)1 : (byte)0;
                        outObj.Write(lfeFlags, 0, lfeFlags.Length);
                        outObj.Flush();
                    }

                    float[] posBuf = new float[objCount * 3];
                    short[] objPcm = new short[Math.Max(renderUpdateRate, FrameSizeAu) * objCount];
                    float[] objPeaks = new float[objCount];
                    long emittedObj = 0;

                    while (emittedObj < remObj)
                    {
                        int blkFrames = havePrefetched ? prefetchedFrames : AdvanceBlock();
                        havePrefetched = false;
                        if (blkFrames <= 0) break;

                        int offFrames = 0;
                        if (discardObj > 0)
                        {
                            int sk = (int)Math.Min(discardObj, blkFrames);
                            discardObj -= sk;
                            offFrames = sk;
                        }
                        int av = blkFrames - offFrames;
                        if (av <= 0) continue;
                        int take = (int)Math.Min(av, remObj - emittedObj);

                        int totalVals = take * objCount;
                        if (objPcm.Length < totalVals) objPcm = new short[totalVals];

                        float[][] objSamples = fldObjSamples.GetValue(renderer) as float[][];

                        for (int o = 0; o < objCount; o++)
                        {
                            Source src = renderer.Objects[o];
                            float ax = Math.Clamp(src.Position.X / envX, -1.0f, 1.0f);
                            float ay = Math.Clamp(src.Position.Z / envZ, -1.0f, 1.0f);
                            float az = Math.Clamp(src.Position.Y / envY, -1.0f, 1.0f);
                            posBuf[o * 3 + 0] = ax;
                            posBuf[o * 3 + 1] = ay;
                            posBuf[o * 3 + 2] = az;

                            float[] samples = (objSamples != null && o < objSamples.Length) ? objSamples[o] : null;
                            if (samples != null && samples.Length >= offFrames + take)
                            {
                                for (int f = 0; f < take; f++)
                                {
                                    float s = samples[offFrames + f];
                                    float a = MathF.Abs(s);
                                    if (a > objPeaks[o]) objPeaks[o] = a;

                                    float v = s * PackHeadroomScale;
                                    if (v > 1.0f) v = 1.0f;
                                    else if (v < -1.0f) v = -1.0f;
                                    objPcm[f * objCount + o] = (short)(v * 32767.0f);
                                }
                            }
                            else
                            {
                                for (int f = 0; f < take; f++) objPcm[f * objCount + o] = 0;
                            }
                        }

                        if (outObj != null)
                        {
                            byte[] takeBytes = BitConverter.GetBytes((uint)take);
                            outObj.Write(takeBytes, 0, 4);
                            outObj.Write(MemoryMarshal.AsBytes(posBuf.AsSpan(0, objCount * 3)));
                            outObj.Write(MemoryMarshal.AsBytes(objPcm.AsSpan(0, totalVals)));
                        }
                        emittedObj += take;
                    }

                    swObj.Stop();
                    if (outObj != null)
                    {
                        outObj.Flush();
                    }
                    else
                    {
                        double audioSec = (double)emittedObj / sampleRate;
                        double speedX = swObj.Elapsed.TotalSeconds > 0.01 ? (audioSec / swObj.Elapsed.TotalSeconds) : 0.0;
                        Console.WriteLine($"Benchmark Objetos ({(fastUpdate != null ? "Update directo" : "Listener fallback")}) completado: {emittedObj} muestras ({audioSec:F2} s) en {swObj.Elapsed.TotalSeconds:F2} s -> {speedX:F2}x");
                        Console.WriteLine($"EnvironmentSize usado: <{envX:F3}, {envY:F6}, {envZ:F3}>");
                        for (int o = 0; o < objCount; o++)
                        {
                            Source s = renderer.Objects[o];
                            float ax = Math.Clamp(s.Position.X / envX, -1.0f, 1.0f);
                            float ay = Math.Clamp(s.Position.Z / envZ, -1.0f, 1.0f);
                            float az = Math.Clamp(s.Position.Y / envY, -1.0f, 1.0f);
                            Console.WriteLine($"  Obj {o:D2} (LFE={s.LFE,-5}): Peak={objPeaks[o]:F4} | ADM=({ax,+5:F2}, {ay,+5:F2}, {az,+5:F2})");
                        }
                    }
                    return 0;
                }
                long discardSamples = Math.Max(0, skipSamples);
                long samplesRemaining = (maxSamples > 0)
                    ? maxSamples
                    : Math.Max(0, readerLength - discardSamples);

                Stream stdout = null;
                if (mode == "--pipe")
                {
                    stdout = Console.OpenStandardOutput();
                    // Magic "C715" (0x35313743): indica PCM int16 con margen -6 dB (escala 0.5x)
                    byte[] hdr = new byte[20];
                    BitConverter.GetBytes(0x35313743u).CopyTo(hdr, 0);
                    BitConverter.GetBytes((uint)sampleRate).CopyTo(hdr, 4);
                    BitConverter.GetBytes((uint)BusCount).CopyTo(hdr, 8);
                    BitConverter.GetBytes((ulong)samplesRemaining).CopyTo(hdr, 12);
                    stdout.Write(hdr, 0, hdr.Length);
                    stdout.Flush();
                }

                short[] pcmI16 = new short[Math.Max(renderUpdateRate, FrameSizeAu) * BusCount];
                Stopwatch sw = Stopwatch.StartNew();
                long emitted = 0;

                while (emitted < samplesRemaining)
                {
                    float[] block = listener.Render();
                    int blockFrames = block.Length / BusCount;
                    if (blockFrames <= 0) break;

                    int offsetFrames = 0;
                    if (discardSamples > 0)
                    {
                        int skip = (int)Math.Min(discardSamples, blockFrames);
                        discardSamples -= skip;
                        offsetFrames = skip;
                    }

                    int avail = blockFrames - offsetFrames;
                    if (avail <= 0) continue;

                    int take = (int)Math.Min(avail, samplesRemaining - emitted);

                    if (stdout != null)
                    {
                        int srcBase = offsetFrames * BusCount;
                        int totalVals = take * BusCount;
                        if (pcmI16.Length < totalVals) pcmI16 = new short[totalVals];

                        for (int i = 0; i < totalVals; i++)
                        {
                            float v = block[srcBase + i] * PackHeadroomScale;
                            if (v > 1.0f) v = 1.0f;
                            else if (v < -1.0f) v = -1.0f;
                            pcmI16[i] = (short)(v * 32767.0f);
                        }

                        ReadOnlySpan<byte> bytes = MemoryMarshal.AsBytes(pcmI16.AsSpan(0, totalVals));
                        stdout.Write(bytes);
                    }

                    emitted += take;
                }

                sw.Stop();
                if (stdout != null)
                {
                    stdout.Flush();
                }
                else
                {
                    double audioSec = (double)emitted / sampleRate;
                    double speedX = sw.Elapsed.TotalSeconds > 0.01 ? (audioSec / sw.Elapsed.TotalSeconds) : 0.0;
                    Console.WriteLine($"Benchmark Headless completado: {emitted} muestras ({audioSec:F2} s) en {sw.Elapsed.TotalSeconds:F2} s -> {speedX:F2}x");
                }

                return 0;
            }
            catch (Exception ex)
            {
                Console.Error.WriteLine("Error CavernCli: " + ex.Message);
                return 1;
            }
        }
    }
}