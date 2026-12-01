using System;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Collections.Generic;
using System.Threading;
using System.Threading.Tasks;
using System.Windows.Forms;

[assembly: System.Reflection.AssemblyTitle("Ben 10 UA")]

internal static class Ben10Launcher
{
    private const string Title = "Ben 10 UA";
    private const string SavePrefix = "BLUS30663_";

    [STAThread]
    private static int Main(string[] args)
    {
        bool check = args.Length == 1 && args[0] == "--check";
        try
        {
            string launcherDirectory = AppDomain.CurrentDomain.BaseDirectory;
            string runtimeDirectory = Path.Combine(launcherDirectory, "runtime");
            string candidate = Path.Combine(runtimeDirectory, "Ben10Candidate.exe");
            string eboot = Path.Combine(runtimeDirectory, "EBOOT.elf");
            string firmware = Path.Combine(runtimeDirectory, "firmware");
            RequireFile(candidate);
            RequireFile(eboot);
            RequireFile(Path.Combine(firmware, "sys", "external", "flashMP3.pic"));
            string disc = FindDisc(runtimeDirectory, !check);
            if (check) return 0;

            bool skipStencil = args.Length == 1 && args[0] == "--sem-stencil";
            bool fullIntro = args.Length == 0 || skipStencil || (args.Length == 1 && args[0] == "--full-intro");
            bool previewPhase = args.Length == 1 && args[0] == "--ver-fase";
            bool cheats = args.Length == 1 && args[0] == "--cheats";
            bool skipIntro = cheats || (args.Length == 1 && args[0] == "--pular-vinhetas");
            if (!fullIntro && !previewPhase && !skipIntro)
                throw new ArgumentException("Use --full-intro, --ver-fase, --pular-vinhetas, --cheats ou --sem-stencil.");

            using (var launchLock = new Mutex(false, @"Local\Ben10FullIntroPreview"))
            {
                if (!TryAcquire(launchLock))
                {
                    MessageBox.Show("O Ben 10 já está aberto.", Title);
                    return 1;
                }

                try
                {
                    Application.EnableVisualStyles();
                    Application.SetCompatibleTextRenderingDefault(false);
                    string graphicsFile = Path.Combine(launcherDirectory, "graficos.ini");
                    GraphicsSettings graphics = GraphicsSettings.Load(graphicsFile);
                    using (var dialog = new GraphicsDialog(graphics, cheats))
                    {
                        if (dialog.ShowDialog() != DialogResult.OK) return 0;
                        graphics = dialog.Settings;
                        cheats = dialog.Cheats;
                    }
                    graphics.Save(graphicsFile);
                    return Run(candidate, eboot, disc, firmware, launcherDirectory,
                        fullIntro && !cheats, previewPhase, skipStencil, cheats, graphics);
                }
                finally
                {
                    launchLock.ReleaseMutex();
                }
            }
        }
        catch (Exception error)
        {
            if (check) Console.Error.WriteLine(error.Message);
            else MessageBox.Show(error.Message, Title, MessageBoxButtons.OK, MessageBoxIcon.Error);
            return 1;
        }
    }

    private static string FindDisc(string runtimeDirectory, bool allowOverride)
    {
        string configured = allowOverride ? Environment.GetEnvironmentVariable("PS3_VFS_ROOT") : null;
        if (!string.IsNullOrWhiteSpace(configured))
        {
            string root = Path.GetFullPath(configured);
            if (!HasDisc(root))
                throw new DirectoryNotFoundException("PS3_VFS_ROOT não aponta para os dados do disco: " + root);
            return root;
        }

        if (HasDisc(runtimeDirectory)) return runtimeDirectory;
        throw new DirectoryNotFoundException("Não encontrei PS3_GAME\\USRDIR em " + runtimeDirectory);
    }

    private static bool HasDisc(string root)
    {
        return File.Exists(Path.Combine(root, "PS3_GAME", "USRDIR", "EBOOT.BIN")) &&
               File.Exists(Path.Combine(root, "PS3_GAME", "USRDIR", "global", "loading.ps3"));
    }

    private static void RequireFile(string path)
    {
        if (!File.Exists(path))
            throw new FileNotFoundException("Arquivo necessário para abrir o jogo: " + path);
    }

    private static bool TryAcquire(Mutex launchLock)
    {
        try
        {
            return launchLock.WaitOne(0);
        }
        catch (AbandonedMutexException)
        {
            return true;
        }
    }

    private static int Run(string candidate, string eboot, string disc, string firmware,
        string launcherDirectory, bool fullIntro, bool previewPhase, bool skipStencil, bool cheats,
        GraphicsSettings graphics)
    {
        string session = Path.Combine(launcherDirectory, "sessoes", DateTime.Now.ToString("yyyyMMdd-HHmmss-fff"));
        string gameData = cheats ? Path.Combine(launcherDirectory, "dados-cheats") : PrepareGameData(launcherDirectory);
        string hdd0 = Directory.CreateDirectory(Path.Combine(gameData, "dev_hdd0")).FullName;
        string hdd1 = Directory.CreateDirectory(Path.Combine(gameData, "dev_hdd1")).FullName;
        Directory.CreateDirectory(session);
        var startInfo = new ProcessStartInfo(candidate, "\"" + eboot + "\"")
        {
            WorkingDirectory = session,
            UseShellExecute = false,
            CreateNoWindow = true,
            RedirectStandardOutput = true,
            RedirectStandardError = true
        };
        startInfo.EnvironmentVariables["PS3_VFS_ROOT"] = disc;
        startInfo.EnvironmentVariables["PS3_HDD0_ROOT"] = hdd0;
        startInfo.EnvironmentVariables["PS3_HDD1_ROOT"] = hdd1;
        startInfo.EnvironmentVariables["PS3_GAMEDATA_ROOT"] = gameData;
        startInfo.EnvironmentVariables["PS3_DEV_FLASH"] = firmware;
        startInfo.EnvironmentVariables["BEN10_JQ_EXPERIMENTAL"] = "1";
        startInfo.EnvironmentVariables["SPURS_TASKATTR_DESC"] = "1";
        startInfo.EnvironmentVariables["RD_SPU_INTERP"] = "1";
        startInfo.EnvironmentVariables["RD_SPU_INTERP_ASYNC"] = "1";
        startInfo.EnvironmentVariables["D3D12_VSYNC"] = "0";
        if (string.IsNullOrEmpty(startInfo.EnvironmentVariables["SPU_DECODE_CACHE"]))
            startInfo.EnvironmentVariables["SPU_DECODE_CACHE"] = "1";
        if (string.IsNullOrEmpty(startInfo.EnvironmentVariables["PS3_VERBOSE"]))
            startInfo.EnvironmentVariables["PS3_VERBOSE"] = "0";
        if (string.IsNullOrEmpty(startInfo.EnvironmentVariables["D3D12_INDEX_CACHE"]))
            startInfo.EnvironmentVariables["D3D12_INDEX_CACHE"] = "1";
        if (string.IsNullOrEmpty(startInfo.EnvironmentVariables["D3D12_NATIVE_INDICES"]))
            startInfo.EnvironmentVariables["D3D12_NATIVE_INDICES"] = "1";
        if (string.IsNullOrEmpty(startInfo.EnvironmentVariables["D3D12_VP_VERTICES"]))
            startInfo.EnvironmentVariables["D3D12_VP_VERTICES"] = "524288";
        if (string.IsNullOrEmpty(startInfo.EnvironmentVariables["GCM_RT_FEEDBACK"]))
            startInfo.EnvironmentVariables["GCM_RT_FEEDBACK"] = "1";
        if (fullIntro)
        {
            startInfo.EnvironmentVariables.Remove("BEN10_SKIP_INTRO");
            startInfo.EnvironmentVariables["GCM_TRACK_DISPLAY"] = "1";
            startInfo.EnvironmentVariables["GCM_HOLD_MOVIE"] = "1";
        }
        else
        {
            startInfo.EnvironmentVariables["BEN10_SKIP_INTRO"] = "1";
            startInfo.EnvironmentVariables.Remove("GCM_TRACK_DISPLAY");
            startInfo.EnvironmentVariables.Remove("GCM_HOLD_MOVIE");
        }
        startInfo.EnvironmentVariables.Remove("PS3_MUTE");
        startInfo.EnvironmentVariables.Remove("PS3_NO_AUDIO");
        startInfo.EnvironmentVariables.Remove("PAD_SCRIPT");
        startInfo.EnvironmentVariables.Remove("PAD_STICK");
        startInfo.EnvironmentVariables.Remove("PAD_FILE");
        startInfo.EnvironmentVariables.Remove("PAD_AUTOPRESS");
        startInfo.EnvironmentVariables["AUDIO_RATE"] = "1";
        startInfo.EnvironmentVariables["BEN10_AUDIO_DMA_FIFO"] = "1";
        startInfo.EnvironmentVariables["BEN10_AUDIO_STRETCH"] = "1";
        startInfo.EnvironmentVariables["BEN10_BINK_AOT"] = "1";
        string ultimateScripts = Path.Combine(Path.GetDirectoryName(candidate), "ultimate-globals.ds");
        if (File.Exists(ultimateScripts))
            startInfo.EnvironmentVariables["BEN10_ULTIMATE_SCRIPTS"] = ultimateScripts;
        startInfo.EnvironmentVariables.Remove("BEN10_BINK_HIRES_WAIT");
        startInfo.EnvironmentVariables["RSX_VP_STENCIL"] = skipStencil ? "0" : "1";
        if (skipStencil || string.IsNullOrEmpty(startInfo.EnvironmentVariables["RSX_ZETA_TEXTURES"]))
            startInfo.EnvironmentVariables["RSX_ZETA_TEXTURES"] = skipStencil ? "0" : "1";
        startInfo.EnvironmentVariables["RSX_TEXTURE_SAMPLERS"] = "1";
        startInfo.EnvironmentVariables["RSX_TEXTURE_MIPS"] = "1";
        startInfo.EnvironmentVariables["RSX_TEXTURE_ANISOTROPY"] = graphics.Textures == 2 ? "16" : graphics.Textures == 1 ? "8" : "1";
        startInfo.EnvironmentVariables["BEN10_ANTIALIASING"] = graphics.Antialiasing.ToString(System.Globalization.CultureInfo.InvariantCulture);
        startInfo.EnvironmentVariables["BEN10_POSTFX"] = graphics.PostEffects.ToString(System.Globalization.CultureInfo.InvariantCulture);
        startInfo.EnvironmentVariables["BEN10_UPSCALE"] = graphics.Upscale ? "1" : "0";
        startInfo.EnvironmentVariables["PS3_TITLE"] = cheats ? Title + " - perfil de cheats" : Title;
        if (previewPhase)
        {
            startInfo.EnvironmentVariables["GCM_PREVIEW_RT"] = "E4F0000";
            startInfo.EnvironmentVariables["VP_NOFIXPROJ"] = "1";
            startInfo.EnvironmentVariables["PS3_TITLE"] = "Ben 10 - visualização da primeira fase";
        }
        else
        {
            startInfo.EnvironmentVariables.Remove("GCM_PREVIEW_RT");
        }
        using (var stdout = OpenLog(session, "stdout.log"))
        using (var stderr = OpenLog(session, "stderr.log"))
        using (var game = Process.Start(startInfo))
        {
            Task output = game.StandardOutput.BaseStream.CopyToAsync(stdout);
            Task errors = game.StandardError.BaseStream.CopyToAsync(stderr);
            game.WaitForExit();
            Task.WaitAll(output, errors);
            return game.ExitCode;
        }
    }

    private static string SavedataPath(string gameData)
    {
        return Path.Combine(gameData, "dev_hdd0", "home", "00000001", "savedata");
    }

    internal static string PrepareGameData(string launcherDirectory)
    {
        string gameData = Path.Combine(launcherDirectory, "dados");
        string target = Directory.CreateDirectory(SavedataPath(gameData)).FullName;
        string sessions = Path.Combine(launcherDirectory, "sessoes");
        if (!Directory.Exists(sessions)) return gameData;

        var newest = new Dictionary<string, FileInfo>(StringComparer.OrdinalIgnoreCase);
        foreach (string session in Directory.EnumerateDirectories(sessions))
        {
            string savedata = SavedataPath(Path.Combine(session, "gamedata"));
            if (!Directory.Exists(savedata)) continue;
            foreach (string slot in Directory.EnumerateDirectories(savedata, SavePrefix + "*"))
            {
                string name = Path.GetFileName(slot);
                if (Directory.Exists(Path.Combine(target, name)) || !CompleteSave(slot)) continue;
                var game = new FileInfo(Path.Combine(slot, "GAME"));
                FileInfo previous;
                if (!newest.TryGetValue(name, out previous) || game.LastWriteTimeUtc > previous.LastWriteTimeUtc)
                    newest[name] = game;
            }
        }

        foreach (var save in newest)
        {
            string temporary = Path.Combine(target, ".import-" + Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(temporary);
            try
            {
                foreach (var file in save.Value.Directory.EnumerateFiles())
                {
                    if ((file.Attributes & FileAttributes.ReparsePoint) != 0)
                        throw new IOException("Save com arquivo redirecionado: " + file.FullName);
                    file.CopyTo(Path.Combine(temporary, file.Name));
                }
                Directory.Move(temporary, Path.Combine(target, save.Key));
            }
            finally
            {
                if (Directory.Exists(temporary)) Directory.Delete(temporary, true);
            }
        }
        return gameData;
    }

    private static bool CompleteSave(string slot)
    {
        foreach (string name in new[] { "PARAM.SFO", "GAME", "MISS", "SETTINGS", "POS", "UPG", "PROFILES" })
        {
            var file = new FileInfo(Path.Combine(slot, name));
            if (!file.Exists || file.Length == 0) return false;
        }
        return true;
    }

    private static FileStream OpenLog(string session, string name)
    {
        // Write pipe output directly so it can be read even if the runtime hangs.
        return new FileStream(Path.Combine(session, name), FileMode.CreateNew, FileAccess.Write, FileShare.Read, 1, true);
    }
}

internal sealed class GraphicsSettings
{
    internal readonly int Textures;
    internal readonly int Antialiasing;
    internal readonly int PostEffects;
    internal readonly bool Upscale;

    internal GraphicsSettings(int textures, int antialiasing, int postEffects, bool upscale)
    {
        Textures = textures;
        Antialiasing = antialiasing;
        PostEffects = postEffects;
        Upscale = upscale;
    }

    internal static GraphicsSettings Load(string path)
    {
        int textures = 2;
        int antialiasing = 2;
        int postEffects = 2;
        bool upscale = true;
        if (File.Exists(path))
        {
            foreach (string line in File.ReadLines(path))
            {
                string[] parts = line.Split(new[] { '=' }, 2);
                int level;
                if (parts.Length != 2 || !int.TryParse(parts[1], out level) || level < 0 || level > 4) continue;
                if (parts[0].Trim() == "texturas" && level <= 2) textures = level;
                if (parts[0].Trim() == "antisserrilhamento") antialiasing = level;
                if (parts[0].Trim() == "pos-processamento" && level <= 2) postEffects = level;
                if (parts[0].Trim() == "reconstrucao-espacial" && level <= 1) upscale = level == 1;
            }
        }
        return new GraphicsSettings(textures, antialiasing, postEffects, upscale);
    }

    internal void Save(string path)
    {
        string temporary = Path.Combine(Path.GetDirectoryName(path), Path.GetRandomFileName());
        try
        {
            File.WriteAllLines(temporary, new[] {
                "texturas=" + Textures, "antisserrilhamento=" + Antialiasing, "pos-processamento=" + PostEffects,
                "reconstrucao-espacial=" + (Upscale ? "1" : "0")
            });
            if (File.Exists(path)) File.Replace(temporary, path, null);
            else File.Move(temporary, path);
        }
        finally
        {
            if (File.Exists(temporary)) File.Delete(temporary);
        }
    }
}

internal sealed class GraphicsDialog : Form
{
    private readonly ComboBox textures;
    private readonly ComboBox antialiasing;
    private readonly ComboBox postEffects;
    private readonly ComboBox output;
    private readonly CheckBox cheatProfile;

    internal bool Cheats { get { return cheatProfile.Checked; } }

    internal GraphicsSettings Settings
    {
        get { return new GraphicsSettings(textures.SelectedIndex, antialiasing.SelectedIndex, postEffects.SelectedIndex, output.SelectedIndex == 1); }
    }

    internal GraphicsDialog(GraphicsSettings settings, bool cheats)
    {
        Text = "Ben 10 UA";
        StartPosition = FormStartPosition.CenterScreen;
        FormBorderStyle = FormBorderStyle.FixedDialog;
        MaximizeBox = false;
        MinimizeBox = false;
        AutoScaleMode = AutoScaleMode.Dpi;
        AutoScaleDimensions = new SizeF(96, 96);
        Font = SystemFonts.MessageBoxFont;
        ClientSize = new Size(425, 335);

        var layout = new TableLayoutPanel
        {
            Dock = DockStyle.Fill, Padding = new Padding(18, 14, 18, 14),
            ColumnCount = 1, RowCount = 10
        };
        layout.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        for (int row = 0; row < 9; row++) layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        layout.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
        textures = AddChoice(layout, "&Texturas", settings.Textures,
            "Original", "Alta (8×)", "Máxima (16× + mipmaps trilineares)");
        antialiasing = AddChoice(layout, "&Antisserrilhamento", settings.Antialiasing,
            "Desligado", "FXAA rápido", "FXAA qualidade máxima", "SSAA 1,5×", "SSAA 2×");
        postEffects = AddChoice(layout, "&Pós-processamento", settings.PostEffects,
            "Desligado", "Sutil", "Moderno");
        output = AddChoice(layout, "&Saída de vídeo", settings.Upscale ? 1 : 0,
            "720p nativa", "1080p com reconstrução espacial");
        antialiasing.SelectedIndexChanged += delegate { UpdateOutputChoices(); };
        UpdateOutputChoices();
        cheatProfile = new CheckBox { Text = "&Perfil de cheats", AutoSize = true, Checked = cheats };
        layout.Controls.Add(cheatProfile, 0, 8);

        var buttons = new FlowLayoutPanel { Dock = DockStyle.Fill, FlowDirection = FlowDirection.RightToLeft, WrapContents = false };
        var play = new Button { Text = "&Jogar", DialogResult = DialogResult.OK, Width = 95, Height = 30 };
        var cancel = new Button { Text = "Cancelar", DialogResult = DialogResult.Cancel, Width = 95, Height = 30 };
        buttons.Controls.Add(play);
        buttons.Controls.Add(cancel);
        layout.Controls.Add(buttons, 0, 9);
        Controls.Add(layout);
        AcceptButton = play;
        CancelButton = cancel;
    }

    private void UpdateOutputChoices()
    {
        bool ssaa = antialiasing.SelectedIndex >= 3;
        output.Items[0] = ssaa ? "720p com SSAA" : "720p nativa";
        output.Items[1] = ssaa ? "1080p com SSAA" : "1080p com reconstrução espacial";
    }

    private static ComboBox AddChoice(TableLayoutPanel layout, string label, int selected, params string[] choices)
    {
        var caption = new Label { Text = label, AutoSize = true, Margin = new Padding(3, 4, 3, 5) };
        var input = new ComboBox
        {
            AccessibleName = label.Replace("&", ""), DropDownStyle = ComboBoxStyle.DropDownList,
            Dock = DockStyle.Top, Margin = new Padding(3, 0, 3, 14)
        };
        input.Items.AddRange(choices);
        input.SelectedIndex = selected;
        layout.Controls.Add(caption);
        layout.Controls.Add(input);
        return input;
    }
}
