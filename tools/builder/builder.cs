// NSMBWii-3DS-Builder.exe: unpacks the tools it carries, then runs
// tools/builder/build_cia.py on what was dropped on it.
using System;
using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Reflection;
using System.Threading;
using System.Windows.Forms;

[assembly: AssemblyTitle("NSMBWii 3DS Builder")]
[assembly: AssemblyProduct("NSMBWii 3DS Builder")]

static class Builder
{
    [STAThread]
    static int Main(string[] args)
    {
        Console.Title = "NSMBWii 3DS Builder";
        Console.WriteLine("New Super Mario Bros. Wii for Nintendo 3DS - builder\n");
        int rc = 1;
        try { rc = Run(args); }
        catch (Exception e) { Console.WriteLine("\nSTOPPED: " + e.Message); }
        if (!args.Contains("--no-pause"))
        {
            Console.WriteLine("\nPress any key to close.");
            try { Console.ReadKey(true); } catch (InvalidOperationException) { }
        }
        return rc;
    }

    static int Run(string[] args)
    {
        string disc = args.FirstOrDefault(a => !a.StartsWith("--"));
        if (disc == null)
        {
            Console.WriteLine("Drop your disc image, or the folder of your extracted disc, on this program.\n"
                            + "You can also pick a disc image now.");
            using (var d = new OpenFileDialog { Title = "Your New Super Mario Bros. Wii disc image", Filter = "Wii disc image (*.iso)|*.iso|All files|*.*" })
            {
                if (d.ShowDialog() != DialogResult.OK) return 1;
                disc = d.FileName;
            }
        }
        disc = Path.GetFullPath(disc).TrimEnd('\\');
        if (!File.Exists(disc) && !Directory.Exists(disc)) throw new Exception("not found: " + disc);

        // One build at a time: they share the unpacked folder.
        bool first;
        using (var one = new Mutex(true, "NSMBWii-3DS-Builder", out first))
        {
            if (!first) throw new Exception("the builder is already running.");
            string kit = Unpack();
            string cia = Path.Combine(OutputFolder(), "nsmbw3ds_full.cia");
            string src = Path.Combine(kit, "src");
            var p = new ProcessStartInfo(Path.Combine(kit, "python", "python.exe"),
                "-u \"" + Path.Combine(src, "tools", "builder", "build_cia.py") + "\" \"" + disc + "\" \"" + cia + "\" --kit \"" + kit + "\"")
            { UseShellExecute = false, WorkingDirectory = src };
            using (var run = Process.Start(p))
            {
                run.WaitForExit();
                if (run.ExitCode != 0) return run.ExitCode;
            }
            Console.WriteLine("\nCopy it to the SD card of your 3DS and install it with FBI.\n"
                            + "Sound needs dspfirm.cdc in the card's 3ds folder (the DSP1 app makes it).\n"
                            + "It contains your copy of the game: do not share it.");
            return 0;
        }
    }

    // Beside this program, or on the desktop if that folder is read-only.
    static string OutputFolder()
    {
        string here = AppDomain.CurrentDomain.BaseDirectory;
        try
        {
            string probe = Path.Combine(here, Path.GetRandomFileName());
            File.WriteAllText(probe, "");
            File.Delete(probe);
            return here;
        }
        catch (Exception) { return Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory); }
    }

    static string Unpack()
    {
        string home = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        if (home.Any(c => c > 126))          // the compiler cannot open such paths
            home = Environment.GetFolderPath(Environment.SpecialFolder.CommonApplicationData);
        string root = Path.Combine(home, "NSMBWii-3DS-Builder");
        var me = Assembly.GetExecutingAssembly();
        string id = me.ManifestModule.ModuleVersionId.ToString("N");
        string mark = Path.Combine(root, "ready.txt");
        if (File.Exists(mark) && File.ReadAllText(mark) == id) return root;
        Console.WriteLine("Unpacking the tools to " + root);
        if (Directory.Exists(root)) Directory.Delete(root, true);
        Directory.CreateDirectory(root);
        using (var s = me.GetManifestResourceStream("kit.zip"))
        using (var z = new ZipArchive(s))
            z.ExtractToDirectory(root);
        File.WriteAllText(mark, id);
        return root;
    }
}
