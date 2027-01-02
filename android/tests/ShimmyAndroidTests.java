// SPDX-License-Identifier: MIT
import io.shimmy.installer.ShimmyApkPack;
import io.shimmy.installer.ShimmyCrashReport;
import io.shimmy.installer.ShimmyCrashStore;
import io.shimmy.installer.ShimmyGameConfig;
import io.shimmy.installer.ShimmyLaunchArguments;
import io.shimmy.installer.ShimmyPickCopy;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;
import java.util.zip.ZipOutputStream;

/**
 * Pure-JVM unit tests for Shimmy's Android helper classes (zero Gradle, zero AndroidX), for the
 * single game APK model: one APK that starts the game, no media setup, no
 * installer, no on device APK building and no debug flags.
 */
public final class ShimmyAndroidTests {
    private static int passed = 0;

    private static void check(boolean cond, String msg) {
        if (!cond) {
            throw new AssertionError("FAIL: " + msg);
        }
        passed++;
    }

    public static void main(String[] args) throws Exception {
        testConfigNativePort();
        testConfigSdlPort();
        testConfigRefusals();
        testConfigFromAssets();
        testLaunchArguments();
        testLaunchArgumentsForwarded();
        testPlayerFacingCopy();
        testCrashReportFormat();
        testCrashStoreHandoff();
        testCrashHistoryCap();
        testPickCopy();
        testApkPackTool();
        testApkPackNativeLibModes();
        testSingleApkManifest();
        testNoInstallerOrDebugLeftovers();
        System.out.println("ShimmyAndroidTests passed (" + passed + " assertions).");
    }

    // ---- Shared helpers ----

    private static InputStream text(String s) {
        return new java.io.ByteArrayInputStream(s.getBytes(StandardCharsets.UTF_8));
    }

    private static File freshDir(String name) throws IOException {
        File dir = Files.createTempDirectory("shimmy-" + name).toFile();
        dir.deleteOnExit();
        return dir;
    }

    private static void deleteRecursive(File f) {
        if (f == null || !f.exists()) {
            return;
        }
        if (f.isDirectory()) {
            File[] kids = f.listFiles();
            if (kids != null) {
                for (File k : kids) {
                    deleteRecursive(k);
                }
            }
        }
        f.delete();
    }

    private static String read(File f) throws IOException {
        return new String(Files.readAllBytes(f.toPath()), StandardCharsets.UTF_8);
    }

    private static File sourceDir() {
        String root = System.getProperty("shimmy.source.dir");
        check(root != null && new File(root, "android").isDirectory(), "shimmy.source.dir names the source tree");
        return new File(root);
    }

    private interface IoAction {
        void run() throws IOException;
    }

    private static boolean refusesIo(IoAction action, String messagePart) {
        try {
            action.run();
        } catch (IllegalArgumentException expected) {
            return expected.getMessage() != null && expected.getMessage().contains(messagePart);
        } catch (IOException unexpected) {
            return false;
        }
        return false;
    }

    private static boolean namesLibrary(String s) {
        return s != null && s.toLowerCase(Locale.ROOT).contains("shimmy");
    }

    // ---- Declarative config ----

    private static final String QUILLMOOR_PROPS = String.join("\n",
        "# native port",
        "gameId=quillmoor",
        "title=Quillmoor",
        "accentRgb=#2563EB",
        "issueUrl=https://example.org/quillmoor/issues/new",
        "captureStderrLog=true",
        "");

    private static final String BRINDLEBOX_PROPS = String.join("\n",
        "gameId=brindlebox",
        "title=Brindlebox",
        "accentRgb=0xC76B12",
        "targetActivityClass=io.shimmy.installer.ShimmySdlGameActivity",
        "");

    private static ShimmyGameConfig config(String props) throws IOException {
        return ShimmyGameConfig.fromProperties(text(props));
    }

    private static void testConfigNativePort() throws IOException {
        ShimmyGameConfig c = config(QUILLMOOR_PROPS);
        check(c.getGameId().equals("quillmoor") && c.getTitle().equals("Quillmoor"), "props ids");
        check(c.getAccentRgb() == 0x2563EB && c.getAccentArgb() == 0xFF2563EB, "props #RRGGBB accent");
        check(c.getIssueUrl().equals("https://example.org/quillmoor/issues/new"), "props issue url");
        check(c.isCaptureStderrLog(), "captureStderrLog=true");
        check(c.getTargetActivityClass().equals(ShimmyGameConfig.DEFAULT_TARGET_ACTIVITY)
                  && c.getTargetActivityClass().equals("io.shimmy.installer.ShimmyNativeGameActivity"),
              "the target defaults to the native game Activity");
    }

    private static void testConfigSdlPort() throws IOException {
        ShimmyGameConfig c = config(BRINDLEBOX_PROPS);
        check(c.getAccentRgb() == 0xC76B12, "0x accent");
        check(c.getIssueUrl() == null, "an absent key is null");
        check(!c.isCaptureStderrLog(), "captureStderrLog defaults to false");
        check(c.getTargetActivityClass().equals("io.shimmy.installer.ShimmySdlGameActivity"), "SDL target");
    }

    private static void testConfigRefusals() {
        check(refusesIo(() -> config(BRINDLEBOX_PROPS.replace("accentRgb=0xC76B12", "accentRgb=orange")),
                  "accentRgb"), "a malformed accent names accentRgb");
        check(refusesIo(() -> config(BRINDLEBOX_PROPS.replace("gameId=brindlebox", "")), "gameId"),
              "a missing gameId is named");
        check(refusesIo(() -> config(BRINDLEBOX_PROPS.replace("io.shimmy.installer.ShimmySdlGameActivity", "Game")),
                  "targetActivityClass"), "a target must be fully qualified");
        check(refusesIo(() -> config(BRINDLEBOX_PROPS + "captureStderrLog=sure\n"), "captureStderrLog"),
              "a malformed capture flag is named");
        check(refusesIo(() -> ShimmyGameConfig.fromProperties(null), "null"), "a null stream is refused");
    }

    /** A Context whose assets are a map and whose package has one versionName. */
    private static android.content.Context fakeContext(final Map<String, String> assets, final String pkg,
                                                       final String versionName) {
        final android.content.res.AssetManager am = new android.content.res.AssetManager() {
            @Override
            public InputStream open(String fileName) throws IOException {
                String body = assets.get(fileName);
                if (body == null) {
                    throw new java.io.FileNotFoundException(fileName);
                }
                return text(body);
            }
        };
        final android.content.pm.PackageManager pm = new android.content.pm.PackageManager() {
            @Override
            public android.content.pm.PackageInfo getPackageInfo(String packageName, int flags)
                throws NameNotFoundException {
                if (!packageName.equals(pkg) || versionName == null) {
                    throw new NameNotFoundException(packageName);
                }
                android.content.pm.PackageInfo info = new android.content.pm.PackageInfo();
                info.versionName = versionName;
                return info;
            }
        };
        return new android.content.Context() {
            @Override
            public android.content.res.AssetManager getAssets() {
                return am;
            }

            @Override
            public String getPackageName() {
                return pkg;
            }

            @Override
            public android.content.pm.PackageManager getPackageManager() {
                return pm;
            }
        };
    }

    private static void testConfigFromAssets() {
        Map<String, String> assets = new LinkedHashMap<>();
        assets.put(ShimmyGameConfig.PROPERTIES_ASSET, BRINDLEBOX_PROPS);
        android.content.Context ctx = fakeContext(assets, "org.brindlebox.game", "3.1.0");
        check(ShimmyGameConfig.fromAssets(ctx).getGameId().equals("brindlebox"), "fromAssets reads the asset");
        check(ShimmyGameConfig.versionName(ctx).equals("3.1.0"), "versionName of the running game");
        check(ShimmyGameConfig.versionName(fakeContext(assets, "org.x", null)).equals("0"),
              "a package with no versionName reads 0");
        boolean missing = false;
        try {
            ShimmyGameConfig.fromAssets(fakeContext(new LinkedHashMap<>(), "org.x", "1"));
        } catch (IllegalStateException expected) {
            missing = expected.getMessage().contains("Rebuild");
        }
        check(missing, "a missing game properties asset asks for a rebuild");
    }

    // ---- Player facing copy ----

    private static void testLaunchArguments() {
        check(ShimmyLaunchArguments.of(false, null).length == 0, "a start with no extra asks for no arguments");
        String[] given = {"+set", "name", "", "+demo"};
        String[] read = ShimmyLaunchArguments.of(true, given);
        check(Arrays.equals(read, given) && read != given, "the words arrive unchanged, in a copy");
        for (Object wrong : new Object[] {null, "+demo", Integer.valueOf(1), new String[] {"+demo", null},
                                          new String[] {"+de\0mo"}}) {
            boolean refused = false;
            try {
                ShimmyLaunchArguments.of(true, wrong);
            } catch (IllegalArgumentException expected) {
                refused = expected.getMessage().contains(ShimmyLaunchArguments.EXTRA);
            }
            check(refused, "a wrong extra is refused by name");
        }
    }

    /** The two Activities need android.jar, so their use of the extra is read from their sources. */
    private static void testLaunchArgumentsForwarded() throws IOException {
        String launch = read(new File(sourceDir(), "android/java/io/shimmy/installer/ShimmyLaunchActivity.java"));
        check(launch.contains("game.putExtra(ShimmyLaunchArguments.EXTRA, arguments)"),
              "the launcher forwards the arguments to the game Activity");
        String sdl = read(new File(sourceDir(), "android/sdl/io/shimmy/installer/ShimmySdlGameActivity.java"));
        check(sdl.contains("protected String[] getArguments()") && sdl.contains("ShimmyLaunchArguments.of("),
              "SDL gets the arguments of the intent");
    }

    private static void testPlayerFacingCopy() throws IOException {
        String summary = ShimmyCrashReport.summary(null);
        check(summary.equals("The game stopped with an error. A report was saved on this device."),
              "the crash summary is two plain facts");
        check(!summary.contains("unless") && !summary.contains("Nothing is sent") && !summary.contains("anywhere"),
              "the crash summary carries no reassurance filler");
        check(!namesLibrary(summary), "the crash summary never names the library");
    }

    // ---- Crash reporter ----

    private static void testCrashReportFormat() {
        ShimmyCrashReport.Header header = new ShimmyCrashReport.Header(
            "example-game", "Example Game", "1.2.0", "Android 15 (API 35)", "arm64-v8a", 4242);
        IllegalStateException error = new IllegalStateException("level 3\nfailed");
        Thread thread = new Thread("render");
        ShimmyCrashReport rec = ShimmyCrashReport.fromThrowable(header, thread, error, 86400L);
        String text = rec.toRecordText();
        check(text.startsWith("format=shimmy-crash-1\n"), "record starts with the format line");
        check(text.contains("exception_message=level 3 failed\n"), "a line break in a value becomes a space");
        check(text.contains("\nstack=java.lang.IllegalStateException: level 3\n"), "stack lines are recorded");
        check(text.endsWith("end=1\n"), "record ends with the end marker");

        ShimmyCrashReport back = ShimmyCrashReport.parse(text);
        check(back != null && back.getLong("pid") == 4242 && back.get("title").equals("Example Game"),
              "record roundtrips");
        check(back.what().equals("java.lang.IllegalStateException"), "what names the exception class");
        check(back.getStack().size() >= 2, "stack roundtrips");
        check(back.bundleName().equals("19700102-000000-4242"), "bundle name is UTC stamp and pid");

        String report = back.formatReport(null, null);
        check(report.startsWith("Example Game crash report\n\n"), "report heading");
        check(report.contains("Game: Example Game 1.2.0 (example-game)\n"), "report game line");
        check(report.contains("Platform: android, Android 15 (API 35), arm64-v8a\n"), "report platform line");
        check(report.contains("Time: 1970-01-02 00:00:00 UTC\n"), "report time line");
        check(report.contains("Thread: render\n"), "report thread line");
        check(report.contains("Exception: java.lang.IllegalStateException: level 3 failed\n"), "report exception");
        check(report.contains("\nStack:\n"), "report stack section");

        ShimmyCrashReport nativeRec = ShimmyCrashReport.parse(
            "format=shimmy-crash-1\nbuild_commit=abc1234\npid=7\ntime_unix=0\nsignal=11\nsignal_name=SIGSEGV\n"
            + "signal_code=1\nfault_address=0x0000000000000000\nprogram_counter=0x0000000000000000\n"
            + "stack_pointer=0x0000007fe0001000\nreg=PC=0x0000000000000000\nreg=LR=0x0000007000012340\n"
            + "stack_word=0x0000007000012340 libgame.so+0x12340\n"
            + "backtrace=0x0000000000000000\nbacktrace=0x0000007000012340 libgame.so+0x12340\n"
            + "module=0x0000007000000000 0x40000 libgame.so\nend=1\n");
        check(nativeRec != null && nativeRec.what().equals("SIGSEGV"), "a native record parses");
        check(nativeRec.getRegisters().size() == 2 && nativeRec.getStackWords().size() == 1
              && nativeRec.getBacktrace().size() == 2 && nativeRec.getModules().size() == 1,
              "native diagnostic sections parse");
        String nativeFmt = nativeRec.formatReport("Example Game", "1.2.0");
        check(nativeFmt.contains("Signal: SIGSEGV (11), code 1\n"),
              "a native record formats with the fallback title");
        check(nativeFmt.contains("Build commit: abc1234\n")
              && nativeFmt.contains("\nRegisters:\n")
              && nativeFmt.contains("libgame.so+0x12340")
              && nativeFmt.contains("\nLoaded modules:\n"),
              "native report includes build commit, registers, stack words, backtrace, and modules");
        check(ShimmyCrashReport.parse("format=other\n") == null, "a foreign record is refused");

        check(back.issueTitle(null, null).equals("Crash: java.lang.IllegalStateException in Example Game 1.2.0"),
              "issue title");
        String link = ShimmyCrashReport.issueLink("https://example.org/o/g/issues/new",
            "Crash: SIGSEGV in Example Game 1.2.0", "A b&c\n", 1800);
        check(link.equals("https://example.org/o/g/issues/new?title=Crash%3A%20SIGSEGV%20in%20Example%20Game%201.2.0"
            + "&body=A%20b%26c%0A"), "issue link encodes like the C library");
        check(ShimmyCrashReport.issueLink("https://example.org/new?labels=crash", "t", null, 10)
            .equals("https://example.org/new?labels=crash&title=t"), "an existing query joins with &");
        StringBuilder longReport = new StringBuilder();
        for (int i = 0; i < 100; i++) {
            longReport.append("0123456789abcdefghijklmnopqrstu\n");
        }
        String cut = ShimmyCrashReport.issueLink("https://e.org/n", "t", longReport.toString(), 100);
        check(cut.contains("full%20report"), "a cut body points at the full report");
        check(ShimmyCrashReport.issueLink(null, "t", "r", 10) == null, "no issue url builds no link");
    }

    private static void testCrashStoreHandoff() throws IOException {
        File dir = freshDir("crash");
        ShimmyCrashReport.Header header = new ShimmyCrashReport.Header(
            "example-game", "Example Game", "1.2.0", "Android 15", "arm64-v8a", 99);
        final Throwable[] seen = new Throwable[1];
        Thread.UncaughtExceptionHandler previous = (t, e) -> seen[0] = e;
        Thread.UncaughtExceptionHandler h = ShimmyCrashStore.handler(dir, header, previous);
        RuntimeException boom = new RuntimeException("boom");
        h.uncaughtException(Thread.currentThread(), boom);
        check(seen[0] == boom, "the previous handler still receives the exception");
        check(new File(dir, "pending-99.crash").isFile(), "the handler wrote the pending record synchronously");

        Files.write(new File(dir, "pending-5.crash").toPath(), "torn".getBytes(StandardCharsets.UTF_8));
        ShimmyCrashStore.Bundle b = ShimmyCrashStore.collect(dir, "Example Game", "1.2.0");
        check(b != null && b.record.getLong("pid") == 99, "collect finds the record");
        check(b.reportFile().isFile() && new File(b.dir, ShimmyCrashStore.RAW_FILE).isFile(),
              "bundle holds report.txt and crash.txt");
        check(b.report.contains("Exception: java.lang.RuntimeException: boom"), "bundle report names the exception");
        check(!new File(dir, "pending-99.crash").exists(), "the pending record moved");
        String[] aside = dir.list((d, n) -> n.matches("\\d{8}-\\d{6}-pending-5\\.crash\\.unreadable"));
        check(aside != null && aside.length == 1, "a torn record is set aside under its time");
        check(ShimmyCrashStore.collect(dir, "Example Game", "1.2.0") == null, "a second collect finds nothing");

        // The bundle folder cannot be made while a file holds its name and every suffix of it.
        ShimmyCrashReport late = ShimmyCrashReport.parse("format=shimmy-crash-1\npid=7\ntime_unix=0\nend=1\n");
        ShimmyCrashStore.writePending(dir, late);
        for (int i = 1; i < 100; i++) {
            String suffix = i == 1 ? "" : "-" + i;
            Files.write(new File(dir, "19700101-000000-7" + suffix).toPath(), new byte[0]);
        }
        check(ShimmyCrashStore.collect(dir, "Example Game", "1.2.0") == null
                  && new File(dir, "pending-7.crash").isFile(),
              "a record that cannot be bundled stays pending");
    }

    private static void testCrashHistoryCap() throws IOException {
        File dir = freshDir("history");
        for (int i = 0; i < ShimmyCrashStore.MAX_RETAINED; i++) {
            String stamp = "20260101-0000" + (i < 10 ? "0" : "") + i;
            oldBundle(dir, stamp + "-7");
            Files.write(new File(dir, stamp + "-pending-7.crash.unreadable").toPath(), new byte[0]);
        }
        oldBundle(dir, "screens");
        Files.write(new File(dir, "notes.unreadable").toPath(), new byte[0]);
        ShimmyCrashStore.collect(dir, "Example Game", "1.2.0");
        check(new File(dir, "20260101-000000-7").isDirectory(), "nothing is removed at the cap");

        Files.write(new File(dir, "pending-9.crash.unreadable").toPath(), new byte[0]);
        Files.write(new File(dir, "pending-6.crash").toPath(), "torn".getBytes(StandardCharsets.UTF_8));
        // Its clock is behind every kept bundle.
        ShimmyCrashStore.writePending(dir,
            ShimmyCrashReport.parse("format=shimmy-crash-1\npid=8\ntime_unix=0\nend=1\n"));
        ShimmyCrashStore.Bundle b = ShimmyCrashStore.collect(dir, "Example Game", "1.2.0");
        check(b != null && b.reportFile().isFile(), "the bundle just collected stays");
        check(!new File(dir, "20260101-000000-7").exists() && new File(dir, "20260101-000001-7").isDirectory(),
              "the oldest bundle goes");
        check(!new File(dir, "pending-9.crash.unreadable").exists(), "the file without a stamp goes first");
        check(!new File(dir, "20260101-000000-pending-7.crash.unreadable").exists()
                  && new File(dir, "20260101-000001-pending-7.crash.unreadable").isFile(),
              "the oldest stamped file goes next");
        check(new File(dir, "screens").isDirectory() && new File(dir, "notes.unreadable").isFile(),
              "other names stay");
    }

    private static void oldBundle(File dir, String name) throws IOException {
        File bundle = new File(dir, name);
        check(bundle.mkdirs(), "old bundle folder created");
        Files.write(new File(bundle, ShimmyCrashStore.REPORT_FILE).toPath(), new byte[0]);
    }

    // ---- Host APK assembler ----

    private static void writeBaseApk(File base) throws IOException {
        try (ZipOutputStream zos = new ZipOutputStream(new FileOutputStream(base))) {
            zos.putNextEntry(new ZipEntry("AndroidManifest.xml"));
            zos.write("MANIFEST".getBytes(StandardCharsets.UTF_8));
            zos.closeEntry();
            zos.putNextEntry(new ZipEntry("resources.arsc"));
            zos.write("ARSC".getBytes(StandardCharsets.UTF_8));
            zos.closeEntry();
            zos.putNextEntry(new ZipEntry("res/mipmap-xxxhdpi-v4/ic_launcher.png"));
            zos.write(new byte[] {(byte) 0x89, 'P', 'N', 'G'});
            zos.closeEntry();
        }
    }

    private static void testApkPackTool() throws Exception {
        File dir = Files.createTempDirectory("shimmy_pack_").toFile();
        try {
            File base = new File(dir, "base.apk");
            writeBaseApk(base);
            File dex = new File(dir, "classes.dex");
            Files.write(dex.toPath(), "DEX".getBytes(StandardCharsets.UTF_8));
            File so = new File(dir, "libgame.so");
            Files.write(so.toPath(), new byte[5000]);
            File audio = new File(dir, "libaudio.so");
            Files.write(audio.toPath(), new byte[3333]);
            File props = new File(dir, "g.properties");
            Files.write(props.toPath(), "gameId=g\n".getBytes(StandardCharsets.UTF_8));
            File docs = new File(dir, "docs");
            new File(docs, "sub").mkdirs();
            Files.write(new File(docs, "readme.txt").toPath(), new byte[777]);
            Files.write(new File(docs, "sub/b.txt").toPath(), new byte[3]);
            File unsigned = new File(dir, "unsigned.apk");

            List<String> a = ShimmyApkPack.run(new String[] {"assemble", "--base", base.getPath(),
                "--out", unsigned.getPath(), "--dex", dex.getPath(),
                "--lib", "arm64-v8a=" + audio.getPath(), "--lib", "arm64-v8a=" + so.getPath(),
                "--lib", "arm64-v8a=" + so.getPath(), "--lib", "x86_64=" + so.getPath(),
                "--asset", "shimmy-game.properties=" + props.getPath(), "--asset-dir", "docs=" + docs.getPath()});
            check(a.get(0).contains("(10 entries)"), "one assembly holds base, DEX, libraries and assets: " + a);
            String[] want = {"--entry", "classes.dex", "--entry", "lib/arm64-v8a/libgame.so",
                "--entry", "lib/arm64-v8a/libaudio.so", "--entry", "lib/x86_64/libgame.so",
                "--entry", "assets/shimmy-game.properties", "--entry", "assets/docs/sub/b.txt"};
            List<String> v = ShimmyApkPack.run(concat(new String[] {"verify", "--apk", unsigned.getPath()}, want));
            check(v.get(0).startsWith("verified ") && v.get(0).contains("10 entries"), "assembled APK verifies: " + v);

            try (ZipFile zf = new ZipFile(unsigned)) {
                check(zf.getEntry("lib/arm64-v8a/libaudio.so").getMethod() == ZipEntry.STORED
                          && zf.getEntry("lib/arm64-v8a/libgame.so").getMethod() == ZipEntry.STORED,
                      "native libraries are stored");
                check(zf.getEntry("resources.arsc").getMethod() == ZipEntry.STORED, "resources.arsc is stored");
                check(zf.getEntry("assets/docs/readme.txt").getMethod() == ZipEntry.STORED, "assets are stored");
                check(zf.getEntry("classes.dex").getMethod() == ZipEntry.DEFLATED, "DEX is compressed");
                check(zf.getEntry("lib/arm64-v8a/libgame.so").getSize() == 5000, "library bytes survive");
                EntryNames names = new EntryNames(zf);
                check(!names.any(n -> n.endsWith(".apk")), "the APK nests no APK");
                check(!names.any(n -> n.startsWith("META-INF/")), "the assembler leaves signing to apksigner");
            }
            Map<String, Long> offsets = dataOffsets(unsigned);
            check(offsets.get("lib/arm64-v8a/libgame.so") % ShimmyApkPack.ALIGN_LIB == 0
                      && offsets.get("lib/x86_64/libgame.so") % ShimmyApkPack.ALIGN_LIB == 0
                      && offsets.get("lib/arm64-v8a/libaudio.so") % ShimmyApkPack.ALIGN_LIB == 0,
                  "every native library is 16 KiB aligned");
            check(offsets.get("resources.arsc") % 4 == 0 && offsets.get("assets/docs/readme.txt") % 4 == 0,
                  "every other stored entry is 4 byte aligned");

            check(packFails(new String[] {"verify", "--apk", unsigned.getPath(), "--entry", "lib/x86/libgame.so"},
                      "missing lib/x86/libgame.so"),
                  "a missing entry is named");
            File renamed = new File(new File(dir, "b"), "libgame.so");
            renamed.getParentFile().mkdirs();
            Files.write(renamed.toPath(), new byte[2]);
            check(packUsage(new String[] {"assemble", "--base", base.getPath(), "--out", unsigned.getPath(),
                      "--lib", "arm64-v8a=" + so.getPath(), "--lib", "arm64-v8a=" + renamed.getPath()}),
                  "two different files for one library entry are a usage error");
            check(packUsage(new String[] {"sign", "--in", unsigned.getPath()}),
                  "the host tool has no sign command; apksigner signs");
            check(packUsage(new String[] {"assemble", "--base", base.getPath(), "--out", unsigned.getPath(),
                      "--lib", "arm64-v8a"}),
                  "a lib without abi=path is a usage error");
            check(packUsage(new String[] {"assemble", "--base", base.getPath(), "--out", unsigned.getPath(),
                      "--asset", "../x=" + props.getPath()}),
                  "an asset leaving assets/ is a usage error");
            check(packUsage(new String[] {"assemble", "--base", base.getPath(), "--out", unsigned.getPath(),
                      "--dex", props.getPath()}),
                  "a DEX that is not classesN.dex is a usage error");
            check(packUsage(new String[] {"verify", "--apk", unsigned.getPath(), "--entri", "classes.dex"}),
                  "a misspelled flag is a usage error, never a check that does not run");
            check(packUsage(new String[] {"verify", "--apk", unsigned.getPath(), "--allow-unstripped", "true"}),
                  "--allow-unstripped takes yes or no");
            Files.createSymbolicLink(new File(docs, "gone.txt").toPath(), new File("no-such-target").toPath());
            check(packFails(new String[] {"assemble", "--base", base.getPath(), "--out", unsigned.getPath(),
                      "--asset-dir", "docs=" + docs.getPath()}, "gone.txt"),
                  "an asset that cannot be read is named, never left out");
            check(packUsage(new String[] {"frobnicate"}), "an unknown command is a usage error");
            check(packUsage(new String[0]), "no command is a usage error");
        } finally {
            deleteRecursive(dir);
        }
    }

    /** A minimal little endian ELF64 file with one section header, a symbol table or a string table. */
    private static byte[] fakeElf(boolean withSymtab, int padding) {
        byte[] b = new byte[128 + padding];
        b[0] = 0x7F;
        b[1] = 'E';
        b[2] = 'L';
        b[3] = 'F';
        b[4] = 2;
        b[5] = 1;
        b[0x28] = 64;
        b[0x3A] = 64;
        b[0x3C] = 1;
        b[64 + 4] = (byte) (withSymtab ? 2 : 3);
        return b;
    }

    private static void testApkPackNativeLibModes() throws Exception {
        File dir = Files.createTempDirectory("shimmy_libmode_").toFile();
        try {
            File base = new File(dir, "base.apk");
            writeBaseApk(base);
            File stripped = new File(dir, "libstripped.so");
            Files.write(stripped.toPath(), fakeElf(false, 200000));
            File fat = new File(dir, "libfat.so");
            Files.write(fat.toPath(), fakeElf(true, 200000));
            check(ShimmyApkPack.hasSymbolTable(Files.readAllBytes(fat.toPath())), "a symbol table is found");
            check(!ShimmyApkPack.hasSymbolTable(Files.readAllBytes(stripped.toPath())), "a stripped library has none");
            check(!ShimmyApkPack.hasSymbolTable(new byte[300]), "a file that is not ELF has none");

            // Stored, the default: a stripped library passes and an unstripped one is named.
            File storedApk = new File(dir, "stored.apk");
            ShimmyApkPack.run(new String[] {"assemble", "--base", base.getPath(), "--out", storedApk.getPath(),
                "--lib", "arm64-v8a=" + stripped.getPath()});
            ShimmyApkPack.run(new String[] {"verify", "--apk", storedApk.getPath(), "--entry",
                "lib/arm64-v8a/libstripped.so"});
            File fatApk = new File(dir, "fat.apk");
            ShimmyApkPack.run(new String[] {"assemble", "--base", base.getPath(), "--out", fatApk.getPath(),
                "--lib", "arm64-v8a=" + fat.getPath()});
            check(packFails(new String[] {"verify", "--apk", fatApk.getPath()}, "libfat.so is not stripped"),
                  "an unstripped native library fails verify");
            ShimmyApkPack.run(new String[] {"verify", "--apk", fatApk.getPath(), "--allow-unstripped", "yes"});

            // Deflated: smaller, no alignment demanded, and verify must be told the mode.
            File deflatedApk = new File(dir, "deflated.apk");
            ShimmyApkPack.run(new String[] {"assemble", "--base", base.getPath(), "--out", deflatedApk.getPath(),
                "--lib", "arm64-v8a=" + stripped.getPath(), "--native-libs", "deflated"});
            ShimmyApkPack.run(new String[] {"verify", "--apk", deflatedApk.getPath(), "--native-libs", "deflated",
                "--entry", "lib/arm64-v8a/libstripped.so"});
            try (ZipFile zf = new ZipFile(deflatedApk)) {
                ZipEntry e = zf.getEntry("lib/arm64-v8a/libstripped.so");
                check(e.getMethod() == ZipEntry.DEFLATED && e.getSize() == 200128, "the library is deflated whole");
                check(e.getCompressedSize() < 1000, "a library of zeros deflates to under 1 KB");
            }
            check(deflatedApk.length() < storedApk.length() / 10, "the deflated APK is a tenth of the stored one");
            check(packFails(new String[] {"verify", "--apk", deflatedApk.getPath()}, "is compressed"),
                  "a deflated library fails the stored verify");
            check(packFails(new String[] {"verify", "--apk", storedApk.getPath(), "--native-libs", "deflated"},
                      "is stored"),
                  "a stored library fails the deflated verify");
            check(packUsage(new String[] {"verify", "--apk", storedApk.getPath(), "--native-libs", "zip"}),
                  "an unknown library mode is a usage error");
        } finally {
            deleteRecursive(dir);
        }
    }

    /** Names of every entry of a ZipFile, with one predicate. */
    private static final class EntryNames {
        private final List<String> names = new ArrayList<>();

        EntryNames(ZipFile zf) {
            java.util.Enumeration<? extends ZipEntry> e = zf.entries();
            while (e.hasMoreElements()) {
                names.add(e.nextElement().getName());
            }
        }

        boolean any(java.util.function.Predicate<String> p) {
            for (String n : names) {
                if (p.test(n)) {
                    return true;
                }
            }
            return false;
        }
    }

    /** Reads the local headers and maps each entry to the offset of its data. */
    private static Map<String, Long> dataOffsets(File apk) throws IOException {
        Map<String, Long> out = new LinkedHashMap<>();
        byte[] all = Files.readAllBytes(apk.toPath());
        int pos = 0;
        while (pos + 30 <= all.length && le32(all, pos) == 0x04034B50) {
            long size = le32(all, pos + 18) & 0xFFFFFFFFL;
            int nameLen = le16(all, pos + 26);
            int extraLen = le16(all, pos + 28);
            String name = new String(all, pos + 30, nameLen, StandardCharsets.UTF_8);
            long data = pos + 30L + nameLen + extraLen;
            out.put(name, data);
            pos = (int) (data + size);
        }
        return out;
    }

    private static int le16(byte[] b, int off) {
        return (b[off] & 0xFF) | ((b[off + 1] & 0xFF) << 8);
    }

    private static int le32(byte[] b, int off) {
        return le16(b, off) | (le16(b, off + 2) << 16);
    }

    private static String[] concat(String[] a, String[] b) {
        String[] out = Arrays.copyOf(a, a.length + b.length);
        System.arraycopy(b, 0, out, a.length, b.length);
        return out;
    }

    private static boolean packFails(String[] args, String messagePart) {
        try {
            ShimmyApkPack.run(args);
        } catch (IOException e) {
            return e.getMessage() != null && e.getMessage().contains(messagePart);
        } catch (ShimmyApkPack.UsageException e) {
            return false;
        }
        return false;
    }

    private static boolean packUsage(String[] args) {
        try {
            ShimmyApkPack.run(args);
        } catch (ShimmyApkPack.UsageException e) {
            return true;
        } catch (Exception e) {
            return false;
        }
        return false;
    }

    // ---- Single APK manifest and leftovers ----

    /** The text of one activity element of the manifest template, from its name to its end. */
    private static String activity(String xml, String name) {
        int at = xml.indexOf("android:name=\"" + name + "\"");
        check(at >= 0, "the manifest declares " + name);
        int open = xml.lastIndexOf("<activity", at);
        int selfClose = xml.indexOf("/>", at);
        int close = xml.indexOf("</activity>", at);
        int next = xml.indexOf("<activity", at);
        int end;
        if (close >= 0 && (next < 0 || close < next)) {
            end = close;
        } else {
            end = selfClose;
        }
        return xml.substring(open, end);
    }

    private static void testSingleApkManifest() throws IOException {
        File templates = new File(sourceDir(), "android/templates");
        String[] left = templates.list();
        check(left != null && Arrays.asList(left).equals(Collections.singletonList("AndroidManifest.game.xml.in")),
              "the game manifest is the only manifest template: " + Arrays.toString(left));
        String xml = read(new File(templates, "AndroidManifest.game.xml.in"));
        String body = xml.substring(xml.indexOf("<manifest"));
        check(body.contains("android:hasFragileUserData=\"true\""),
              "hasFragileUserData lets Android's uninstall offer Keep app data");
        check(body.contains("android:allowBackup=\"false\"")
                  && body.contains("android:extractNativeLibs=\"@SHIMMY_EXTRACT_NATIVE_LIBS@\""),
              "the application keeps backup off and takes extractNativeLibs from the packaging mode");
        for (String banned : new String[] {"uses-permission", "REQUEST_INSTALL_PACKAGES", "REQUEST_DELETE_PACKAGES",
                                           "<provider", "<profileable", "android:debuggable", "android:testOnly",
                                           "<queries", "Uninstall"}) {
            check(!body.contains(banned), "the game manifest holds no " + banned);
        }

        String launcher = activity(body, "io.shimmy.installer.ShimmyLaunchActivity");
        check(launcher.contains("android.intent.category.LAUNCHER") && launcher.contains("android:exported=\"true\""),
              "ShimmyLaunchActivity is the one launcher");
        check(launcher.contains("Theme.NoDisplay") && !launcher.contains("screenOrientation"),
              "the launcher shows no window and locks no orientation");
        check(body.indexOf("android.intent.category.LAUNCHER") == body.lastIndexOf("android.intent.category.LAUNCHER"),
              "the APK has exactly one launcher icon");
        String game = activity(body, "@SHIMMY_GAME_ACTIVITY@");
        check(game.contains("android:exported=\"false\"") && game.contains("@SHIMMY_GAME_ACTIVITY_META@"),
              "the game Activity is private and takes its library meta-data");
        check(game.contains("android:screenOrientation=\"sensorLandscape\""),
              "the game starts landscape and turns to either side under a system rotation lock");
        check(!body.contains("ortrait\""), "no Activity locks the orientation to portrait");
        String crash = activity(body, "io.shimmy.installer.ShimmyCrashReportActivity");
        check(crash.contains("android:exported=\"false\""), "the crash report stays private");
        String picker = activity(body, "io.shimmy.installer.ShimmyPickFileActivity");
        check(picker.contains("android:exported=\"false\""), "the file picker stays private");
        for (String element : new String[] {game, picker, crash}) {
            List<String> handled = Arrays.asList(attribute(element, "android:configChanges").split("\\|"));
            for (String change : new String[] {"orientation", "screenSize", "screenLayout", "smallestScreenSize",
                                               "density", "keyboard", "keyboardHidden", "uiMode",
                                               "layoutDirection"}) {
                check(handled.contains(change), "a rotation or resize recreates no Activity: " + change);
            }
        }
        String sdl = read(new File(sourceDir(), "android/sdl/io/shimmy/installer/ShimmySdlGameActivity.java"));
        check(sdl.contains("public void setOrientationBis(int w, int h, boolean resizable, String hint) {\n    }"),
              "SDL requests no orientation over the manifest");
    }

    /** The value of one attribute of an element of the manifest template. */
    private static String attribute(String element, String name) {
        int at = element.indexOf(name + "=\"");
        check(at >= 0, "the element sets " + name);
        int from = at + name.length() + 2;
        return element.substring(from, element.indexOf('"', from));
    }

    private static void testPickCopy() throws IOException {
        File root = freshDir("pick");
        byte[] raw = new byte[200_000];
        for (int i = 0; i < raw.length; i++) {
            raw[i] = (byte) (i * 31);
        }
        File target = new File(root, "media/original.bin");
        ShimmyPickCopy.copy(new java.io.ByteArrayInputStream(raw), root, "media/original.bin");
        check(Arrays.equals(Files.readAllBytes(target.toPath()), raw), "the bytes arrive unchanged");

        InputStream broken = new InputStream() {
            @Override
            public int read() throws IOException {
                throw new IOException("broken");
            }
        };
        boolean failed = false;
        try {
            ShimmyPickCopy.copy(broken, root, "media/original.bin");
        } catch (IOException e) {
            failed = true;
        }
        check(failed && Arrays.equals(Files.readAllBytes(target.toPath()), raw), "a failed copy keeps the old file");
        check(!new File(root, "media/original.bin.part").exists(), "a failed copy leaves no part file");

        boolean refused = false;
        try {
            ShimmyPickCopy.copy(text("x"), root, "../outside.bin");
        } catch (IOException e) {
            refused = true;
        }
        check(refused && !new File(root.getParentFile(), "outside.bin").exists(),
              "a path outside app storage is refused");
        deleteRecursive(root);
    }

    private static void collectSources(File dir, List<File> out) {
        File[] kids = dir.listFiles();
        if (kids == null) {
            return;
        }
        Arrays.sort(kids);
        for (File k : kids) {
            if (k.isDirectory()) {
                collectSources(k, out);
            } else if (k.getName().endsWith(".java") || k.getName().endsWith(".xml")
                       || k.getName().endsWith(".in") || k.getName().endsWith(".cmake")
                       || k.getName().equals("CMakeLists.txt")) {
                out.add(k);
            }
        }
    }

    private static void testNoInstallerOrDebugLeftovers() throws IOException {
        File root = sourceDir();
        File javaDir = new File(root, "android/java/io/shimmy/installer");
        for (String gone : new String[] {"ShimmyLocalSigningKey", "ShimmyApkV2Signer", "ShimmyApkZipBuilder",
                                         "ShimmyApkFileProvider", "ShimmyGameApk", "ShimmyUninstallActivity",
                                         "ShimmyUninstallPlan", "ShimmyInstallerActivity", "ShimmyAndroidConfig",
                                         "ShimmyVersion", "ShimmySetupActivity", "ShimmyWizardState",
                                         "ShimmyGameData", "ShimmyMediaExtractor", "ShimmyMediaSelection",
                                         "ShimmyNativeExtractor"}) {
            check(!new File(javaDir, gone + ".java").exists(), gone + " is deleted");
        }

        List<File> sources = new ArrayList<>();
        collectSources(new File(root, "android/java"), sources);
        collectSources(new File(root, "android/sdl"), sources);
        collectSources(new File(root, "android/templates"), sources);
        collectSources(new File(root, "android/tools"), sources);
        sources.add(new File(root, "cmake/ShimmyAndroidApk.cmake"));
        sources.add(new File(root, "CMakeLists.txt"));
        check(sources.size() >= 13, "the Android sources are found: " + sources.size());
        String[] banned = {
            "REQUEST_INSTALL_PACKAGES", "REQUEST_DELETE_PACKAGES", "PackageInstaller", "ACTION_INSTALL_PACKAGE",
            "ACTION_DELETE", "ACTION_UNINSTALL_PACKAGE", "application/vnd.android.package-archive",
            "profileable", "debuggable", "testOnly", "isDebuggable", "FLAG_DEBUGGABLE",
            "ShimmyLocalSigningKey", "ShimmyApkV2Signer", "ShimmyApkZipBuilder", "ShimmyApkFileProvider",
            "ShimmyGameApk", "ShimmyUninstallActivity", "ShimmyUninstallPlan", "ShimmyInstallerActivity",
            "ShimmyAndroidConfig", "ShimmyVersion", "AndroidManifest.installer", "game-template.apk",
            "GAME_TEMPLATE_OUTPUT", "INSTALLER_PACKAGE_ID", "GENERATED_KEY", "nativeExtractIconPng",
            "ShimmyAndroidIcon", "unpackAssetDir", "ShimmySetupActivity", "ShimmyGameData", "NativeExtractor",
            "MediaExtractor", "MediaSelection", "extractorLibrary", "EXTRACTOR_", "MEDIA_", "DATA_MARKER_FILE",
            "PACK_SCHEMA_VERSION"};
        for (File src : sources) {
            String body = read(src);
            if (src.getName().equals("CMakeLists.txt")) {
                // The C library still builds a desktop installer. Only its Android block is audited.
                int at = body.indexOf("SHIMMY_BUILD_ANDROID_TESTS AND NOT CMAKE_CROSSCOMPILING");
                check(at >= 0, "CMakeLists.txt holds the Android test block");
                body = body.substring(at);
            }
            for (String word : banned) {
                check(!body.contains(word), src.getName() + " holds no " + word);
            }
        }
        String cmake = read(new File(root, "cmake/ShimmyAndroidApk.cmake"));
        check(cmake.contains("apksigner") && cmake.contains("KEYSTORE") && cmake.contains("TEST_KEY"),
              "the APK is signed by apksigner with the caller's keystore or the explicit test key");
        check(!cmake.contains("--debug") && !cmake.contains("-g:") && cmake.contains("--release"),
              "d8 builds a release DEX");
    }
}
