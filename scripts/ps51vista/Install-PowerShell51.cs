// Install-PowerShell51.exe - Windows PowerShell 5.1 (WMF 5.1, KB3191566) for Windows Vista x64 SP2.
//
// The Microsoft package is NOT redistributed: the user supplies
// Win7AndW2K8R2-KB3191566-x64.msu (SHA-256 checked). This tool extracts it with
// Vista's expand.exe, stages the files from the component manifests (same rules
// as scripts/build_ps51_vista.py) and installs PowerShell 5.1 side by side with
// Vista's PowerShell 2.0. See docs/powershell51-vista.md.
//
//   Install-PowerShell51.exe [msu-path] [/quiet]
//   Install-PowerShell51.exe /uninstall [/quiet]
//
// Build: scripts/ps51vista/build.ps1 (C# 5, .NET 4, x64, requireAdministrator).
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Security.Principal;
using System.Text;
using System.Xml;
using Microsoft.Win32;

static class Installer
{
    const string MsuName = "Win7AndW2K8R2-KB3191566-x64.msu";
    const string MsuSha256 = "c51abfc65dff5f6858c0b9f6420caa0c166df7a6d8b484f8a3c68ea99f0032b0";
    const string PsVersion = "5.1.14409.1005";
    const string StateKey = @"SOFTWARE\Microsoft\PowerShell\3\VistaSideBySide";
    const string EnvKey = @"SYSTEM\CurrentControlSet\Control\Session Manager\Environment";
    const string MiKey = @"SOFTWARE\Microsoft\Windows\CurrentVersion\Management Infrastructure";
    const string SinkExIid = "{E7D35CFA-348B-485E-B524-252725D697CA}";
    const string SinkExProxy = "{00B8308C-09F2-4c18-A7B0-4594D6B22EFE}";

    static readonly string[] AppLocal = { "mi.dll", "miutils.dll", "mibincodec.dll", "mimofcodec.dll", "wmidcom.dll",
        "Microsoft.Management.Infrastructure.Native.Unmanaged.dll" };
    static readonly string[] PatchSubsystem = { "powershell.exe", "powershell_ise.exe" };
    static readonly string[] WmfModules = { @"PackageManagement\1.0.0.1", @"PowerShellGet\1.0.0.1" };

    static StreamWriter log;
    static bool quiet;

    static string WinDir { get { return Environment.GetEnvironmentVariable("SystemRoot"); } }
    static string Home64 { get { return Path.Combine(WinDir, @"System32\WindowsPowerShell\v5.1"); } }
    static string Home32 { get { return Path.Combine(WinDir, @"SysWOW64\WindowsPowerShell\v5.1"); } }
    // 64-bit process: ProgramFiles is the native folder (Vista has no ProgramW6432).
    static string Pf64 { get { return Environment.GetEnvironmentVariable("ProgramFiles"); } }
    static string Pf32 { get { return Environment.GetEnvironmentVariable("ProgramFiles(x86)"); } }
    static string ExeDir { get { return Path.GetDirectoryName(Assembly.GetEntryAssembly().Location); } }

    static int Main(string[] args)
    {
        // Developer check: stage only, to diff against scripts/build_ps51_vista.py.
        if (args.Length == 3 && args[0] == "/stage") {
            log = new StreamWriter(Stream.Null);
            Stage(args[1], args[2]);
            log.Flush();
            return 0;
        }
        bool uninstall = false;
        string msu = null;
        foreach (string a in args) {
            string l = a.ToLowerInvariant();
            if (l == "/uninstall" || l == "-uninstall" || l == "uninstall") uninstall = true;
            else if (l == "/quiet" || l == "-quiet") quiet = true;
            else msu = a;
        }
        string logPath = Path.Combine(Path.GetTempPath(), "PowerShell51-Vista-Install.log");
        int rc;
        using (log = new StreamWriter(logPath, false, Encoding.UTF8)) {
            Say("Windows PowerShell 5.1 for Windows Vista x64 (VxKex_Vista)");
            Say("log: " + logPath);
            try {
                Preflight();
                rc = uninstall ? Uninstall() : Install(msu);
            } catch (Exception e) {
                Say("ERROR: " + e.Message);
                log.WriteLine(e.ToString());
                rc = 1;
            }
        }
        if (!quiet) {
            Console.WriteLine();
            Console.WriteLine("Enter キーで終了します / Press Enter to exit.");
            Console.ReadLine();
        }
        return rc;
    }

    static void Say(string text)
    {
        Console.WriteLine(text);
        if (log != null) { log.WriteLine(DateTime.Now.ToString("HH:mm:ss ") + text); log.Flush(); }
    }

    static void Preflight()
    {
        OperatingSystem os = Environment.OSVersion;
        if (!Environment.Is64BitProcess || os.Platform != PlatformID.Win32NT)
            throw new Exception("64-bit Windows is required.");
        if (!new WindowsPrincipal(WindowsIdentity.GetCurrent()).IsInRole(WindowsBuiltInRole.Administrator))
            throw new Exception("管理者として実行してください / Run as administrator.");
        using (RegistryKey ndp = Registry.LocalMachine.OpenSubKey(@"SOFTWARE\Microsoft\NET Framework Setup\NDP\v4\Full")) {
            object release = ndp == null ? null : ndp.GetValue("Release");
            if (release == null || (int) release < 378389)
                throw new Exception(".NET Framework 4.5 以降が必要です (4.8 推奨) / .NET Framework 4.5+ is required.");
        }
        Say("OS " + os.Version + ", CLR " + Environment.Version);
    }

    // ------------------------------------------------------------------ install

    static int Install(string msu)
    {
        msu = FindMsu(msu);
        Say("package: " + msu);
        if (!string.Equals(Sha256(msu), MsuSha256, StringComparison.OrdinalIgnoreCase))
            throw new Exception("SHA-256 が一致しません (KB3191566 x64 の MSU ではありません) / SHA-256 mismatch.");

        string work = Path.Combine(Path.GetTempPath(), "ps51vista");
        if (Directory.Exists(work)) Directory.Delete(work, true);
        string msuDir = Path.Combine(work, "msu"), cabDir = Path.Combine(work, "cab"), stage = Path.Combine(work, "stage");
        Directory.CreateDirectory(msuDir);
        Directory.CreateDirectory(cabDir);

        Say("[1/6] MSU を展開中 / extracting MSU ...");
        Expand(msu, msuDir);
        string cab = Path.Combine(msuDir, "Windows6.1-KB3191566-x64.cab");
        if (!File.Exists(cab)) throw new Exception("Windows6.1-KB3191566-x64.cab not found in the MSU.");
        Say("[2/6] CAB を展開中 (数分かかります) / extracting CAB (takes a few minutes) ...");
        Expand(cab, cabDir);

        Say("[3/6] ファイルを準備中 / staging files ...");
        Stage(cabDir, stage);

        Say("[4/6] ファイルをコピー中 / copying files ...");
        UpdateKxDlls();
        CopyTree(Path.Combine(stage, "PSHOME64"), Home64);
        CopyTree(Path.Combine(stage, "PSHOME32"), Home32);
        CopyTree(Path.Combine(stage, "PF64"), Pf64);
        CopyTree(Path.Combine(stage, "PF32"), Pf32);

        Say("[5/6] GAC に登録中 / installing assemblies into the GAC ...");
        List<string> names = new List<string>();
        foreach (string dll in GacCandidates(stage)) names.Add(GacInstall(dll));

        Say("[6/6] レジストリを設定中 / registry ...");
        using (RegistryKey hklm = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry64))
        using (RegistryKey state = hklm.CreateSubKey(StateKey))
            state.SetValue("Assemblies", names.ToArray(), RegistryValueKind.MultiString);
        WriteEngine(RegistryView.Registry64);
        WriteEngine(RegistryView.Registry32);
        SetModulePath(true);
        WriteMi(RegistryView.Registry64, true);
        WriteMi(RegistryView.Registry32, true);

        try { Directory.Delete(work, true); } catch (IOException) { } catch (UnauthorizedAccessException) { }

        string version = Run(Path.Combine(Home64, "powershell.exe"), "-NoProfile -NonInteractive -Command \"$PSVersionTable.PSVersion.ToString()\"");
        Say("powershell.exe (x64): " + version);
        Say(version.Trim() == "5.1.14409.1005"
            ? "完了しました。新しくログオンした後の powershell は 5.1 です (2.0 は powershell -Version 2)。"
            : "インストールは終わりましたが、起動確認に失敗しました。ログを確認してください。");
        return version.Trim() == "5.1.14409.1005" ? 0 : 1;
    }

    static string FindMsu(string msu)
    {
        List<string> candidates = new List<string>();
        if (msu != null) candidates.Add(msu);
        candidates.Add(Path.Combine(ExeDir, MsuName));
        candidates.Add(Path.Combine(Path.GetPathRoot(WinDir), MsuName));
        foreach (string c in candidates) if (File.Exists(c)) return Path.GetFullPath(c);
        throw new Exception(MsuName + " が見つかりません。インストーラと同じフォルダーに置いてください。\n" +
            "Put " + MsuName + " (Microsoft Update Catalog, KB3191566) next to this installer.");
    }

    static void Expand(string source, string target)
    {
        string expand = Path.Combine(WinDir, @"System32\expand.exe");
        string output = Run(expand, "-F:* \"" + source + "\" \"" + target + "\"");
        if (Directory.GetFileSystemEntries(target).Length == 0) {
            log.WriteLine(output);
            throw new Exception("expand.exe failed: " + source);
        }
    }

    static string Run(string exe, string arguments)
    {
        ProcessStartInfo psi = new ProcessStartInfo(exe, arguments);
        psi.UseShellExecute = false;
        psi.RedirectStandardOutput = true;
        psi.RedirectStandardError = true;
        psi.RedirectStandardInput = true;
        psi.CreateNoWindow = true;
        using (Process p = Process.Start(psi)) {
            p.StandardInput.Close();
            string err = null;
            p.ErrorDataReceived += (s, e) => { if (e.Data != null) err += e.Data + "\n"; };
            p.BeginErrorReadLine();
            string output = p.StandardOutput.ReadToEnd();
            p.WaitForExit();
            if (err != null) log.WriteLine(err);
            return output;
        }
    }

    // ------------------------------------------------------------------ staging

    static void Stage(string cab, string stage)
    {
        HashSet<string> langs = new HashSet<string>(StringComparer.OrdinalIgnoreCase) { "none", "en-us" };
        langs.Add(CultureInfo.InstalledUICulture.Name);
        int files = 0;
        foreach (string mf in Directory.GetFiles(cab, "*.manifest")) {
            string comp = Path.GetFileNameWithoutExtension(mf);
            string[] parts = comp.Split('_');
            string arch = parts[0].ToLowerInvariant();
            if (parts.Length < 3 || comp.Contains("languagepack")) continue;
            if (arch != "amd64" && arch != "wow64" && arch != "msil" && arch != "x86") continue;
            if (!langs.Contains(parts[parts.Length - 2])) continue;
            string srcDir = Path.Combine(cab, comp);
            if (!Directory.Exists(srcDir)) continue;
            Dictionary<string, string> present = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            foreach (string f in Directory.GetFiles(srcDir)) present[Path.GetFileName(f)] = f;

            XmlDocument doc = new XmlDocument();
            doc.Load(mf);
            XmlNamespaceManager ns = new XmlNamespaceManager(doc.NameTable);
            ns.AddNamespace("a", "urn:schemas-microsoft-com:asm.v3");
            bool wow = arch == "wow64" || arch == "x86";
            foreach (XmlElement f in doc.SelectNodes("//a:file", ns)) {
                string name = f.GetAttribute("name");
                string src;
                if (name.EndsWith(".lnk", StringComparison.OrdinalIgnoreCase)) continue;
                // A file is stored under its sourceName or, when renamed
                // (PSGet.psd1 -> PowerShellGet.psd1), under its destination name.
                if (!present.TryGetValue(f.HasAttribute("sourceName") ? f.GetAttribute("sourceName") : name, out src) &&
                    !present.TryGetValue(name, out src)) continue;
                string rel;
                if (!f.HasAttribute("destinationPath")) {
                    rel = (arch == "msil" ? "GAC_MSIL" : wow ? "GAC_32" : "GAC_64");
                    string lang = parts[parts.Length - 2];
                    if (lang != "none") rel = Path.Combine(rel, lang);
                } else {
                    rel = MapDestination(f.GetAttribute("destinationPath"), wow);
                    if (rel == null) continue;
                }
                string target = Path.Combine(Path.Combine(stage, rel), name);
                if (File.Exists(target)) continue;
                Directory.CreateDirectory(Path.GetDirectoryName(target));
                File.Copy(src, target);
                files++;
            }
        }
        log.WriteLine("staged " + files + " files");

        foreach (string[] pair in new[] { new[] { "SYS64", "PSHOME64" }, new[] { "SYS32", "PSHOME32" } }) {
            string sys = Path.Combine(stage, pair[0]), home = Path.Combine(stage, pair[1]);
            // WMI v2 client DLLs app-local to powershell.exe; Vista's WMI stays untouched.
            foreach (string n in AppLocal) File.Copy(Path.Combine(sys, n), Path.Combine(home, n), true);
            // IWbemObjectSinkEx marshaling for CIM (wmidcom): Win7 fastprox/wbemsvc copies.
            string mi = Path.Combine(home, "MI");
            Directory.CreateDirectory(mi);
            File.Copy(Path.Combine(sys, @"wbem\fastprox.dll"), Path.Combine(mi, "fastprox.dll"), true);
            File.Copy(Path.Combine(sys, @"wbem\wbemsvc.dll"), Path.Combine(mi, "wbemsvc.dll"), true);
            File.Copy(Path.Combine(sys, "wbemcomn2.dll"), Path.Combine(mi, "wbemcomn2.dll"), true);
            Pe.RetargetImport(Path.Combine(mi, "fastprox.dll"), "api-ms-win-security-lsalookup-l1-1-0.dll", "kxadvapi.dll");
            // NT 6.0 does not create processes from images with subsystem version 6.1.
            foreach (string n in PatchSubsystem) Pe.SetVersion60(Path.Combine(home, n));
        }
    }

    static string MapDestination(string dest, bool wow)
    {
        string d = dest.TrimEnd('\\');
        string low = d.ToLowerInvariant();
        const string psdir = @"\windowspowershell\v1.0";
        if (low.StartsWith("$(runtime.system32)")) {
            string rest = d.Substring("$(runtime.system32)".Length);
            if (rest.ToLowerInvariant().StartsWith(psdir))
                return (wow ? "PSHOME32" : "PSHOME64") + rest.Substring(psdir.Length);
            return (wow ? "SYS32" : "SYS64") + rest;
        }
        if (low.StartsWith("$(runtime.programfiles)") || low.StartsWith("$(runtime.programfilesx86)")) {
            int close = d.IndexOf(')');
            bool x86 = wow || d.Substring(0, close).ToLowerInvariant().Contains("x86");
            return (x86 ? "PF32" : "PF64") + d.Substring(close + 1);
        }
        return null;
    }

    // ------------------------------------------------------------------ files

    static void CopyTree(string from, string to)
    {
        if (!Directory.Exists(from)) return;
        Directory.CreateDirectory(to);
        foreach (string dir in Directory.GetDirectories(from, "*", SearchOption.AllDirectories))
            Directory.CreateDirectory(to + dir.Substring(from.Length));
        foreach (string file in Directory.GetFiles(from, "*", SearchOption.AllDirectories))
            ReplaceFile(file, to + file.Substring(from.Length));
        log.WriteLine("copied " + to);
    }

    // Files in use (powershell.exe running, kxnfx.dll in every .NET process) are
    // moved aside instead of overwritten; leftovers go on the next reboot.
    static void ReplaceFile(string source, string target)
    {
        if (File.Exists(target)) {
            try {
                File.Copy(source, target, true);
                return;
            } catch (IOException) {
            } catch (UnauthorizedAccessException) {
            }
            string aside = target + ".old" + DateTime.Now.Ticks.ToString("x");
            File.Move(target, aside);
            MoveFileEx(aside, null, 4 /* MOVEFILE_DELAY_UNTIL_REBOOT */);
        }
        File.Copy(source, target, true);
    }

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool MoveFileEx(string existing, string newName, int flags);

    // Ship the VxKex pieces PowerShell 5.1 relies on (bundled next to the EXE):
    // kxnfx.dll (TLS via KxSChanl for .NET without VxKex) and KxAdvapi.dll
    // (LookupAccount*Local for the CIM proxy). Only replaces installed copies.
    static void UpdateKxDlls()
    {
        string kexDir = null;
        using (RegistryKey k = Registry.LocalMachine.OpenSubKey(@"SOFTWARE\VXsoft\VxKex"))
            if (k != null) kexDir = k.GetValue("KexDir") as string;
        var targets = new List<string[]>();
        targets.Add(new[] { @"x64\kxnfx.dll", Path.Combine(WinDir, @"System32\kxnfx.dll") });
        targets.Add(new[] { @"x86\kxnfx.dll", Path.Combine(WinDir, @"SysWOW64\kxnfx.dll") });
        targets.Add(new[] { @"x64\KxAdvapi.dll", Path.Combine(WinDir, @"System32\KxAdvapi.dll") });
        targets.Add(new[] { @"x86\KxAdvapi.dll", Path.Combine(WinDir, @"SysWOW64\KxAdvapi.dll") });
        if (kexDir != null) {
            targets.Add(new[] { @"x86\KxAdvapi.dll", Path.Combine(kexDir, @"Kex32\KxAdvapi.dll") });
            targets.Add(new[] { @"x64\KxAdvapi.dll", Path.Combine(kexDir, @"Kex64\KxAdvapi.dll") });
        }
        foreach (string[] t in targets) {
            string src = Path.Combine(ExeDir, t[0]);
            if (!File.Exists(src)) continue;
            if (!File.Exists(t[1])) {
                if (t[0].EndsWith("kxnfx.dll") || t[1].StartsWith(WinDir, StringComparison.OrdinalIgnoreCase))
                    Say("  注意: " + t[1] + " がありません (" + (t[0].Contains("kxnfx") ?
                        "VxKex の .NET 4.8 パッチ未適用: Invoke-WebRequest の TLS 1.2 は Vista 標準のまま" :
                        "VxKex 未インストール: CIM コマンドレットは動作しません") + ")");
                continue;
            }
            if (Sha256(src) == Sha256(t[1])) continue;
            ReplaceFile(src, t[1]);
            Say("  updated " + t[1]);
        }
    }

    static string Sha256(string path)
    {
        using (FileStream fs = File.OpenRead(path))
        using (SHA256 sha = SHA256.Create())
            return BitConverter.ToString(sha.ComputeHash(fs)).Replace("-", "").ToLowerInvariant();
    }

    // ------------------------------------------------------------------ GAC (fusion)

    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("e707dcde-d1cd-11d2-bab9-00c04f8eceae")]
    interface IAssemblyCache
    {
        [PreserveSig] int UninstallAssembly(int flags, [MarshalAs(UnmanagedType.LPWStr)] string name, IntPtr refData, out int disposition);
        [PreserveSig] int QueryAssemblyInfo(int flags, [MarshalAs(UnmanagedType.LPWStr)] string name, IntPtr info);
        [PreserveSig] int CreateAssemblyCacheItem(int flags, IntPtr reserved, out IntPtr item, [MarshalAs(UnmanagedType.LPWStr)] string name);
        [PreserveSig] int CreateAssemblyScavenger(out IntPtr scavenger);
        [PreserveSig] int InstallAssembly(int flags, [MarshalAs(UnmanagedType.LPWStr)] string path, IntPtr refData);
    }

    delegate int CreateAssemblyCacheFn(out IAssemblyCache cache, int reserved);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern IntPtr LoadLibrary(string path);
    [DllImport("kernel32.dll", CharSet = CharSet.Ansi)]
    static extern IntPtr GetProcAddress(IntPtr module, string name);

    static IAssemblyCache cache;

    static IAssemblyCache Cache()
    {
        if (cache != null) return cache;
        IntPtr fusion = LoadLibrary(Path.Combine(RuntimeEnvironment.GetRuntimeDirectory(), "fusion.dll"));
        IntPtr proc = fusion == IntPtr.Zero ? IntPtr.Zero : GetProcAddress(fusion, "CreateAssemblyCache");
        if (proc == IntPtr.Zero) throw new Exception("fusion.dll CreateAssemblyCache not found");
        var create = (CreateAssemblyCacheFn) Marshal.GetDelegateForFunctionPointer(proc, typeof(CreateAssemblyCacheFn));
        Marshal.ThrowExceptionForHR(create(out cache, 0));
        return cache;
    }

    static IEnumerable<string> GacCandidates(string stage)
    {
        foreach (string sub in new[] { "GAC_MSIL", "GAC_64", "GAC_32" }) {
            string dir = Path.Combine(stage, sub);
            if (!Directory.Exists(dir)) continue;
            foreach (string f in Directory.GetFiles(dir, "*.dll", SearchOption.AllDirectories)) {
                try { AssemblyName.GetAssemblyName(f); } catch (BadImageFormatException) { continue; }
                yield return f;
            }
        }
    }

    static string GacInstall(string dll)
    {
        AssemblyName n = AssemblyName.GetAssemblyName(dll);
        Marshal.ThrowExceptionForHR(Cache().InstallAssembly(2 /* FORCE_REFRESH */, dll, IntPtr.Zero));
        string arch = n.ProcessorArchitecture == ProcessorArchitecture.Amd64 ? "AMD64" :
            n.ProcessorArchitecture == ProcessorArchitecture.X86 ? "x86" : "MSIL";
        string name = n.FullName + ", processorArchitecture=" + arch;
        log.WriteLine("GAC " + name);
        return name;
    }

    // ------------------------------------------------------------------ registry

    static void WriteEngine(RegistryView view)
    {
        // Same System32 path in both views: file system redirection maps it to
        // SysWOW64 for 32-bit powershell.exe.
        string home = Home64;
        using (RegistryKey hklm = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, view))
        using (RegistryKey key3 = hklm.CreateSubKey(@"SOFTWARE\Microsoft\PowerShell\3"))
        using (RegistryKey engine = key3.CreateSubKey("PowerShellEngine")) {
            key3.SetValue("Install", 1, RegistryValueKind.DWord);
            engine.SetValue("ApplicationBase", home);
            engine.SetValue("ConsoleHostAssemblyName",
                "Microsoft.PowerShell.ConsoleHost, Version=3.0.0.0, Culture=neutral, PublicKeyToken=31bf3856ad364e35, ProcessorArchitecture=msil");
            engine.SetValue("ConsoleHostModuleName", Path.Combine(home, "Microsoft.PowerShell.ConsoleHost.dll"));
            engine.SetValue("PowerShellVersion", PsVersion);
            engine.SetValue("PSCompatibleVersion", "1.0, 2.0, 3.0, 4.0, 5.0, 5.1");
            engine.SetValue("PSPluginWkrModuleName", Path.Combine(home, "pspluginwkr.dll"));
            engine.SetValue("RuntimeVersion", "v4.0.30319");
        }
    }

    static void SetModulePath(bool install)
    {
        using (RegistryKey hklm = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry64))
        using (RegistryKey env = hklm.OpenSubKey(EnvKey, true)) {
            if (install) {
                string current = (string) env.GetValue("PSModulePath", "", RegistryValueOptions.DoNotExpandEnvironmentNames);
                using (RegistryKey state = hklm.CreateSubKey(StateKey)) {
                    if (state.GetValue("OriginalPSModulePath") == null) state.SetValue("OriginalPSModulePath", current);
                    else current = (string) state.GetValue("OriginalPSModulePath");
                }
                string value = @"%SystemRoot%\system32\WindowsPowerShell\v5.1\Modules;%ProgramFiles%\WindowsPowerShell\Modules";
                if (current.Length > 0) value += ";" + current;
                env.SetValue("PSModulePath", value, RegistryValueKind.ExpandString);
            } else {
                using (RegistryKey state = hklm.OpenSubKey(StateKey)) {
                    object original = state == null ? null : state.GetValue("OriginalPSModulePath");
                    if (original != null) env.SetValue("PSModulePath", (string) original, RegistryValueKind.ExpandString);
                }
            }
        }
        IntPtr result;
        SendMessageTimeout((IntPtr) 0xFFFF, 0x001A, IntPtr.Zero, "Environment", 2, 5000, out result);
    }

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern IntPtr SendMessageTimeout(IntPtr hWnd, uint msg, IntPtr wParam, string lParam, uint flags, uint timeout, out IntPtr result);

    // MI finds its DCOM protocol through the registry, and wmidcom marshals
    // IWbemObjectSinkEx, which Vista's WMI does not register. Both point at the
    // app-local copies in $PSHOME; nothing of Vista's WMI is replaced.
    static void WriteMi(RegistryView view, bool install)
    {
        string home = @"%SystemRoot%\" + (view == RegistryView.Registry64 ? "system32" : "syswow64") + @"\WindowsPowerShell\v5.1";
        using (RegistryKey hklm = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, view)) {
            if (!install) {
                hklm.DeleteSubKeyTree(MiKey + @"\Protocols\WMIDCOM", false);
                hklm.DeleteSubKeyTree(@"SOFTWARE\Classes\Interface\" + SinkExIid, false);
                hklm.DeleteSubKeyTree(@"SOFTWARE\Classes\CLSID\" + SinkExProxy, false);
                hklm.DeleteSubKeyTree(@"SOFTWARE\Classes\CLSID\" + SinkExIid, false);
                bool empty;
                using (RegistryKey p = hklm.OpenSubKey(MiKey + @"\Protocols"))
                    empty = p != null && p.SubKeyCount == 0 && p.ValueCount == 0;
                if (empty) hklm.DeleteSubKeyTree(MiKey, false);
                return;
            }
            using (RegistryKey k = hklm.CreateSubKey(MiKey + @"\Protocols\WMIDCOM\1.0")) {
                k.SetValue("dllPath", home + @"\wmidcom.dll", RegistryValueKind.ExpandString);
                k.SetValue("dllEntryPoint", "MI_Application_InitializeV1");
            }
            using (RegistryKey k = hklm.CreateSubKey(@"SOFTWARE\Classes\Interface\" + SinkExIid)) {
                k.SetValue("", "IWbemObjectSinkEx");
                using (RegistryKey n = k.CreateSubKey("NumMethods")) n.SetValue("", "10");
                using (RegistryKey ps = k.CreateSubKey("ProxyStubClsid32")) ps.SetValue("", SinkExProxy);
            }
            RegisterInproc(hklm, SinkExProxy, "Microsoft WBEM (non)Standard Marshaling for IWbemObjectSinkEx", home + @"\MI\fastprox.dll");
            // Win7 fastprox's marshaler delegates to the MIDL proxy (CLSID = IID) in wbemsvc.dll.
            RegisterInproc(hklm, SinkExIid, "PSFactoryBuffer", home + @"\MI\wbemsvc.dll");
        }
    }

    static void RegisterInproc(RegistryKey hklm, string clsid, string name, string path)
    {
        using (RegistryKey k = hklm.CreateSubKey(@"SOFTWARE\Classes\CLSID\" + clsid)) {
            k.SetValue("", name);
            using (RegistryKey srv = k.CreateSubKey("InprocServer32")) {
                srv.SetValue("", path, RegistryValueKind.ExpandString);
                srv.SetValue("ThreadingModel", "Both");
            }
        }
    }

    // ------------------------------------------------------------------ uninstall

    static int Uninstall()
    {
        string[] names = null;
        using (RegistryKey hklm = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry64))
        using (RegistryKey state = hklm.OpenSubKey(StateKey))
            if (state != null) names = state.GetValue("Assemblies") as string[];
        if (names == null) {
            Say("PowerShell 5.1 (VxKex_Vista) はインストールされていません / not installed.");
            return 0;
        }
        Say("GAC から削除中 / removing assemblies ...");
        foreach (string n in names) {
            int disposition;
            Cache().UninstallAssembly(0, n, IntPtr.Zero, out disposition);
            log.WriteLine("GAC remove " + n + " -> " + disposition);
        }
        Say("レジストリを元に戻しています / restoring registry ...");
        SetModulePath(false);
        WriteMi(RegistryView.Registry64, false);
        WriteMi(RegistryView.Registry32, false);
        foreach (RegistryView view in new[] { RegistryView.Registry64, RegistryView.Registry32 })
            using (RegistryKey hklm = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, view))
                hklm.DeleteSubKeyTree(@"SOFTWARE\Microsoft\PowerShell\3", false);
        Say("ファイルを削除中 / removing files ...");
        foreach (string dir in new[] { Home64, Home32 }) DeleteDir(dir);
        foreach (string pf in new[] { Pf64, Pf32 })
            foreach (string m in WmfModules) {
                string dir = Path.Combine(pf, @"WindowsPowerShell\Modules\" + m);
                DeleteDir(dir);
                // Prune Modules\<name>, Modules and WindowsPowerShell when nothing else is left.
                for (string p = Path.GetDirectoryName(dir); p.Length > pf.Length; p = Path.GetDirectoryName(p))
                    if (Directory.Exists(p) && Directory.GetFileSystemEntries(p).Length == 0) Directory.Delete(p);
            }
        Say("アンインストールしました (Vista の PowerShell 2.0 はそのままです) / uninstalled.");
        return 0;
    }

    static void DeleteDir(string dir)
    {
        if (!Directory.Exists(dir)) return;
        try {
            Directory.Delete(dir, true);
        } catch (Exception e) {
            if (!(e is IOException) && !(e is UnauthorizedAccessException)) throw;
            foreach (string f in Directory.GetFiles(dir, "*", SearchOption.AllDirectories))
                try { File.Delete(f); } catch (Exception) { MoveFileEx(f, null, 4); }
            Say("  一部のファイルは再起動後に削除されます / some files are removed after reboot: " + dir);
        }
    }
}

// Minimal PE editing (no checksum API dependency): offsets are the same in PE32 and PE32+.
static class Pe
{
    public static void SetVersion60(string path)
    {
        byte[] b = File.ReadAllBytes(path);
        int opt = BitConverter.ToInt32(b, 0x3C) + 24;
        foreach (int o in new[] { 40, 48 }) {      // OS version, subsystem version
            b[opt + o] = 6; b[opt + o + 1] = 0; b[opt + o + 2] = 0; b[opt + o + 3] = 0;
        }
        WriteWithChecksum(path, b);
    }

    public static void RetargetImport(string path, string oldName, string newName)
    {
        byte[] b = File.ReadAllBytes(path);
        int nt = BitConverter.ToInt32(b, 0x3C);
        int opt = nt + 24;
        bool plus = BitConverter.ToUInt16(b, opt) == 0x20B;
        int dirs = opt + (plus ? 112 : 96);
        int importRva = BitConverter.ToInt32(b, dirs + 8);
        int sections = opt + BitConverter.ToUInt16(b, nt + 20);
        int count = BitConverter.ToUInt16(b, nt + 6);
        bool hit = false;
        for (int d = Offset(b, sections, count, importRva); ; d += 20) {
            int nameRva = BitConverter.ToInt32(b, d + 12);
            if (nameRva == 0) break;
            int name = Offset(b, sections, count, nameRva);
            int end = Array.IndexOf(b, (byte) 0, name);
            if (!string.Equals(Encoding.ASCII.GetString(b, name, end - name), oldName, StringComparison.OrdinalIgnoreCase)) continue;
            byte[] replacement = Encoding.ASCII.GetBytes(newName);
            if (replacement.Length > end - name) throw new Exception("import name too long");
            Array.Clear(b, name, end - name);
            Array.Copy(replacement, 0, b, name, replacement.Length);
            hit = true;
        }
        if (!hit) throw new Exception(oldName + " import not found in " + path);
        WriteWithChecksum(path, b);
    }

    static int Offset(byte[] b, int sections, int count, int rva)
    {
        for (int i = 0; i < count; i++) {
            int s = sections + i * 40;
            int va = BitConverter.ToInt32(b, s + 12), size = Math.Max(BitConverter.ToInt32(b, s + 8), BitConverter.ToInt32(b, s + 16));
            if (rva >= va && rva < va + size) return rva - va + BitConverter.ToInt32(b, s + 20);
        }
        throw new Exception("RVA not in any section");
    }

    static void WriteWithChecksum(string path, byte[] b)
    {
        int field = BitConverter.ToInt32(b, 0x3C) + 24 + 64;
        Array.Clear(b, field, 4);
        long sum = 0;
        for (int i = 0; i + 1 < b.Length; i += 2) {
            sum += BitConverter.ToUInt16(b, i);
            sum = (sum & 0xFFFF) + (sum >> 16);
        }
        if ((b.Length & 1) != 0) { sum += b[b.Length - 1]; sum = (sum & 0xFFFF) + (sum >> 16); }
        sum = (sum & 0xFFFF) + (sum >> 16);
        uint checksum = (uint) sum + (uint) b.Length;
        Array.Copy(BitConverter.GetBytes(checksum), 0, b, field, 4);
        File.WriteAllBytes(path, b);
    }
}
