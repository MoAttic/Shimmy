// SPDX-License-Identifier: MIT
import io.shimmy.installer.ShimmyApkPack;
import io.shimmy.installer.ShimmyCrashReport;
import io.shimmy.installer.ShimmyCrashStore;
import io.shimmy.installer.ShimmyGameConfig;
import io.shimmy.installer.ShimmyGameData;
import io.shimmy.installer.ShimmyMediaExtractor;
import io.shimmy.installer.ShimmyMediaSelection;
import io.shimmy.installer.ShimmyNativeExtractor;
import io.shimmy.installer.ShimmyWizardState;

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
 * single game APK model: one APK, a first run setup that extracts into app private storage, no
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
        testConfigSingleMedia();
        testConfigMultiMedia();
        testConfigRefusals();
        testConfigFromAssets();
        testGameData();
        testInterruptedCommit();
        testMediaCopies();
        testWizardState();
        testFiveStepFlow();
        testMultiRomParseLog();
        testOverallProgressMath();
        testExtractionAutoForward();
        testPlayerFacingCopy();
        testCrashReportFormat();
        testCrashStoreHandoff();
        testMediaSelection();
        testMultiFileExtractor();
        testApkPackTool();
        testApkPackNativeLibModes();
        testSingleApkManifest();
        testNoInstallerOrDebugLeftovers();
        if (System.getProperty("shimmy.jni.fixture") != null) {
            testNativeExtractorFixture();
            System.out.println("Native extractor fixture ran through android_jni.h.");
        }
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

    private static boolean failsIo(IoAction action, String messagePart) {
        try {
            action.run();
        } catch (IOException expected) {
            return expected.getMessage() != null && expected.getMessage().contains(messagePart);
        }
        return false;
    }

    private static boolean namesLibrary(String s) {
        return s != null && s.toLowerCase(Locale.ROOT).contains("shimmy");
    }

    // ---- Declarative config ----

    private static final String DUTYFREE_PROPS = String.join("\n",
        "# single disc port",
        "gameId=dutyfree2000",
        "title=DutyFree2000",
        "extractorLibrary=dfextract",
        "accentRgb=#2563EB",
        "mediaLabel=TimeSplitters disc image",
        "mediaExtensions=iso,bin, chd",
        "logoAsset=dutyfree2000-logo.png",
        "issueUrl=https://example.org/dutyfree2000/issues/new",
        "dataDir=edition/",
        "dataMarkerFile=disc.bin",
        "captureStderrLog=true",
        "");

    private static final String MONKEYWARS_PROPS = String.join("\n",
        "gameId=monkeywars",
        "title=MonkeyWars",
        "extractorLibrary=mwextract",
        "accentRgb=0xC76B12",
        "mediaLabel=N64 ROM",
        "mediaExtensions=.z64, .n64,.v64;.zip",
        "multiMedia=true",
        "supportUrl=https://example.org/support",
        "targetActivityClass=io.shimmy.installer.ShimmySdlGameActivity",
        "");

    private static ShimmyGameConfig config(String props) throws IOException {
        return ShimmyGameConfig.fromProperties(text(props));
    }

    private static void testConfigSingleMedia() throws IOException {
        ShimmyGameConfig c = config(DUTYFREE_PROPS);
        check(c.getGameId().equals("dutyfree2000") && c.getTitle().equals("DutyFree2000"), "props ids");
        check(c.getExtractorLibrary().equals("dfextract"), "props extractor library");
        check(c.getAccentRgb() == 0x2563EB && c.getAccentArgb() == 0xFF2563EB, "props #RRGGBB accent");
        check(c.getMediaLabel().equals("TimeSplitters disc image"), "props media label");
        check(c.getMediaExtensions().equals(Arrays.asList("iso", "bin", "chd")), "props comma extensions");
        check(!c.isMultiMedia(), "multiMedia defaults to false");
        check(c.getLogoAsset().equals("dutyfree2000-logo.png"), "props logo");
        check(c.getIssueUrl().equals("https://example.org/dutyfree2000/issues/new"), "props issue url");
        check(c.getSupportUrl().equals(ShimmyGameConfig.DEFAULT_SUPPORT_URL)
                  && ShimmyGameConfig.DEFAULT_SUPPORT_URL.equals("https://ko-fi.com/moalawi"),
              "support url defaults to the Ko-fi page");
        check(c.getDataDir().equals("edition"), "data dir loses its trailing slash");
        check(c.getDataMarkerFile().equals("disc.bin"), "data marker");
        check(c.isCaptureStderrLog(), "captureStderrLog=true");
        check(c.getTargetActivityClass().equals(ShimmyGameConfig.DEFAULT_TARGET_ACTIVITY)
                  && c.getTargetActivityClass().equals("io.shimmy.installer.ShimmyNativeGameActivity"),
              "the target defaults to the native game Activity");
    }

    private static void testConfigMultiMedia() throws IOException {
        ShimmyGameConfig c = config(MONKEYWARS_PROPS);
        check(c.isMultiMedia(), "multiMedia=true");
        check(c.getAccentRgb() == 0xC76B12, "0x accent");
        check(c.getMediaExtensions().equals(Arrays.asList(".z64", ".n64", ".v64", ".zip")),
              "extensions split on commas and semicolons");
        check(c.getSupportUrl().equals("https://example.org/support"), "support url");
        check(c.getIssueUrl() == null && c.getLogoAsset() == null, "absent keys are null");
        check(c.getDataDir().equals(ShimmyGameConfig.DEFAULT_DATA_DIR) && c.getDataDir().equals("game"),
              "data dir defaults to game");
        check(c.getDataMarkerFile() == null, "no marker by default");
        check(!c.isCaptureStderrLog(), "captureStderrLog defaults to false");
        check(c.getTargetActivityClass().equals("io.shimmy.installer.ShimmySdlGameActivity"), "SDL target");
        check(config(MONKEYWARS_PROPS.replace("mediaLabel=N64 ROM\n", "")).getMediaLabel().equals("Game media"),
              "media label defaults to Game media");
        check(config(MONKEYWARS_PROPS.replace("supportUrl=https://example.org/support", "supportUrl=   "))
                  .getSupportUrl().equals(ShimmyGameConfig.DEFAULT_SUPPORT_URL),
              "a blank supportUrl keeps the default page");
    }

    private static void testConfigRefusals() {
        check(refusesIo(() -> config(MONKEYWARS_PROPS.replace("accentRgb=0xC76B12", "accentRgb=orange")),
                  "accentRgb"), "a malformed accent names accentRgb");
        check(refusesIo(() -> config(MONKEYWARS_PROPS.replace("multiMedia=true", "multiMedia=maybe")),
                  "multiMedia"), "a malformed boolean names multiMedia");
        check(refusesIo(() -> config(MONKEYWARS_PROPS.replace("gameId=monkeywars", "")), "gameId"),
              "a missing gameId is named");
        check(refusesIo(() -> config(MONKEYWARS_PROPS.replace("extractorLibrary=mwextract", "")),
                  "extractorLibrary"), "a missing extractor library is named");
        check(refusesIo(() -> config(MONKEYWARS_PROPS.replace("extractorLibrary=mwextract",
                  "extractorLibrary=libmw.so/x")), "extractorLibrary"), "an extractor path is refused");
        check(refusesIo(() -> config(MONKEYWARS_PROPS + "dataDir=../up\n"), "dataDir"),
              "a data dir leaving filesDir is refused");
        check(refusesIo(() -> config(MONKEYWARS_PROPS + "dataDir=/abs\n"), "dataDir"),
              "an absolute data dir is refused");
        check(refusesIo(() -> config(MONKEYWARS_PROPS + "dataDir=.\n"), "dataDir")
                  && refusesIo(() -> config(MONKEYWARS_PROPS + "dataDir=a/./b\n"), "dataDir"),
              "a data dir that names filesDir itself is refused");
        check(refusesIo(() -> config(MONKEYWARS_PROPS + "dataMarkerFile=a/../../b\n"), "dataMarkerFile"),
              "a marker leaving the data dir is refused");
        check(refusesIo(() -> config(MONKEYWARS_PROPS.replace("io.shimmy.installer.ShimmySdlGameActivity", "Game")),
                  "targetActivityClass"), "a target must be fully qualified");
        check(refusesIo(() -> config(MONKEYWARS_PROPS + "captureStderrLog=sure\n"), "captureStderrLog"),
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
        assets.put(ShimmyGameConfig.PROPERTIES_ASSET, MONKEYWARS_PROPS);
        android.content.Context ctx = fakeContext(assets, "org.monkeywars.game", "3.1.0");
        check(ShimmyGameConfig.fromAssets(ctx).getGameId().equals("monkeywars"), "fromAssets reads the asset");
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

    // ---- Game data folder ----

    private static void testGameData() throws IOException {
        File files = freshDir("files");
        ShimmyGameConfig df = config(DUTYFREE_PROPS);
        File data = ShimmyGameData.dir(files, df);
        File partial = ShimmyGameData.partialDir(files, df);
        check(data.equals(new File(files, "edition")), "the data folder is filesDir/dataDir");
        check(partial.equals(new File(files, "edition.partial")), "the setup extracts beside it");
        check(!ShimmyGameData.isReady(files, df), "a fresh install is not ready, so the launcher runs the setup");

        File stage = ShimmyGameData.begin(files, df);
        check(stage.equals(partial) && stage.isDirectory(), "begin hands the extractor an empty partial folder");
        Files.write(new File(stage, "notes.txt").toPath(), new byte[] {1});
        check(failsIo(() -> ShimmyGameData.commit(files, df, "1.4.0"), "disc.bin"),
              "commit refuses an extraction without the marker file");
        check(!data.exists(), "a refused commit publishes nothing");

        Files.write(new File(stage, "disc.bin").toPath(), new byte[] {2, 3});
        ShimmyGameData.commit(files, df, "1.4.0");
        check(!partial.exists() && new File(data, "disc.bin").isFile(), "commit renames the partial folder");
        check(read(new File(data, ShimmyGameData.READY_STAMP)).equals("1.4.0"), "the stamp names the version");
        check(ShimmyGameData.isReady(files, df), "a committed setup is ready, so the launcher starts the game");

        new File(data, "disc.bin").delete();
        check(!ShimmyGameData.isReady(files, df), "a missing marker sends the player back to setup");

        File again = ShimmyGameData.begin(files, df);
        Files.write(new File(again, "disc.bin").toPath(), new byte[] {4});
        ShimmyGameData.commit(files, df, "1.5.0");
        check(!new File(data, "notes.txt").exists() && new File(data, "disc.bin").length() == 1,
              "a second setup replaces the old data folder whole");

        ShimmyGameData.begin(files, df);
        Files.write(new File(partial, "half.bin").toPath(), new byte[] {5});
        ShimmyGameData.abandon(files, df);
        check(!partial.exists() && ShimmyGameData.isReady(files, df),
              "an abandoned setup removes its partial folder and keeps the committed data");
        ShimmyGameData.begin(files, df);
        Files.write(new File(partial, "stale.bin").toPath(), new byte[] {6});
        check(ShimmyGameData.begin(files, df).list().length == 0, "begin empties a stale partial folder");

        ShimmyGameConfig mw = config(MONKEYWARS_PROPS);
        File mwStage = ShimmyGameData.begin(files, mw);
        new File(mwStage, "packs").mkdirs();
        Files.write(new File(mwStage, "packs/0.bin").toPath(), new byte[] {7});
        ShimmyGameData.commit(files, mw, null);
        check(ShimmyGameData.isReady(files, mw) && new File(files, "game/packs/0.bin").isFile(),
              "a port without a marker is ready once the stamp is written");
        check(failsIo(() -> ShimmyGameData.commit(files, mw, "1"), "setup folder is missing"),
              "commit without begin is refused");
        deleteRecursive(files);

        // The install manifest, a pack schema bump and the sacred user/ folder.
        File files2 = freshDir("files-manifest");
        File data2 = ShimmyGameData.dir(files2, df);
        File first = ShimmyGameData.begin(files2, df);
        Files.write(new File(first, "disc.bin").toPath(), new byte[] {1});
        Files.write(new File(first, "stale.bin").toPath(), new byte[] {1});
        ShimmyGameData.commit(files2, df, "1.0.0");
        String manifest = read(new File(data2, ShimmyGameData.MANIFEST_FILE));
        check(manifest.contains("\"pack_schema_version\": 1") && manifest.contains("\"disc.bin\"")
                  && manifest.contains("\"stale.bin\""),
              "commit writes install-manifest.json with the pack and the files it owns");
        check(ShimmyGameData.installedPackSchema(data2) == 1, "the installed schema reads back");
        Files.createDirectories(new File(data2, "user/saves").toPath());
        Files.write(new File(data2, "user/saves/slot0.sav").toPath(), new byte[] {9});

        ShimmyGameConfig codeOnly = config(DUTYFREE_PROPS + "\n");
        check(ShimmyGameData.isReady(files2, codeOnly), "the same pack schema boots straight in");

        ShimmyGameConfig bumped = config(DUTYFREE_PROPS + "\npackSchemaVersion=2\n");
        check(bumped.getPackSchemaVersion() == 2 && df.getPackSchemaVersion() == 1, "the schema is a config key");
        check(!ShimmyGameData.isReady(files2, bumped), "a pack schema bump sends the player back to setup");
        File redo = ShimmyGameData.begin(files2, bumped);
        Files.write(new File(redo, "disc.bin").toPath(), new byte[] {2});
        ShimmyGameData.commit(files2, bumped, "2.0.0");
        check(ShimmyGameData.isReady(files2, bumped) && ShimmyGameData.installedPackSchema(data2) == 2,
              "the new layout is installed");
        check(!new File(data2, "stale.bin").exists() && !new File(files2, "edition.previous").exists(),
              "the old pack files are gone with no zombie and no leftover folder");
        check(new File(data2, "user/saves/slot0.sav").isFile(), "user/ survives a schema bump");
        check(!read(new File(data2, ShimmyGameData.MANIFEST_FILE)).contains("slot0.sav"),
              "user/ is not a pack file");
        boolean refused = false;
        try {
            config(DUTYFREE_PROPS + "\npackSchemaVersion=0\n");
        } catch (IllegalArgumentException expected) {
            refused = expected.getMessage().contains("packSchemaVersion");
        }
        check(refused, "a zero pack schema is refused");

        Files.write(new File(data2, ShimmyGameData.MANIFEST_FILE).toPath(), new byte[] {'{'});
        check(ShimmyGameData.installedPackSchema(data2) == 0 && !ShimmyGameData.isReady(files2, bumped),
              "a damaged manifest sends the player back to setup");
        check(new File(data2, ShimmyGameData.MANIFEST_FILE).delete() && ShimmyGameData.isReady(files2, bumped),
              "a data folder from before the manifest stays ready");
        deleteRecursive(files2);
    }

    /** One finished setup with a save in user/, and a second one extracted but not committed. */
    private static File secondSetup(File files, ShimmyGameConfig cfg) throws IOException {
        File first = ShimmyGameData.begin(files, cfg);
        Files.write(new File(first, "disc.bin").toPath(), new byte[] {1});
        ShimmyGameData.commit(files, cfg, "1.0.0");
        Files.createDirectories(new File(files, "edition/user").toPath());
        Files.write(new File(files, "edition/user/slot0.sav").toPath(), new byte[] {9});
        File second = ShimmyGameData.begin(files, cfg);
        Files.write(new File(second, "disc.bin").toPath(), new byte[] {2, 2});
        return second;
    }

    // The system can end the app between any two steps of a commit. The save must survive each of them.
    private static void testInterruptedCommit() throws IOException {
        ShimmyGameConfig cfg = config(DUTYFREE_PROPS);

        // Cut off after the old folder stepped aside.
        File files = freshDir("cut-aside");
        File data = ShimmyGameData.dir(files, cfg);
        File save = new File(data, "user/slot0.sav");
        File previous = new File(files, "edition" + ShimmyGameData.PREVIOUS_SUFFIX);
        secondSetup(files, cfg);
        Files.move(data.toPath(), previous.toPath());
        ShimmyGameData.recover(files, cfg);
        check(save.isFile() && !previous.exists() && ShimmyGameData.isReady(files, cfg),
              "a commit cut off before the swap puts the old data back");
        Files.move(data.toPath(), previous.toPath());
        ShimmyGameData.commit(files, cfg, "2.0.0");
        check(save.isFile() && new File(data, "disc.bin").length() == 2 && !previous.exists(),
              "a new setup after the cut keeps the save too");
        deleteRecursive(files);

        // Cut off after the new folder went in, with the save still in the previous folder.
        files = freshDir("cut-swapped");
        data = ShimmyGameData.dir(files, cfg);
        save = new File(data, "user/slot0.sav");
        previous = new File(files, "edition" + ShimmyGameData.PREVIOUS_SUFFIX);
        File partial = secondSetup(files, cfg);
        Files.createDirectories(new File(partial, "user").toPath());
        Files.write(new File(partial, "user/default.cfg").toPath(), new byte[] {3});
        Files.move(data.toPath(), previous.toPath());
        Files.move(partial.toPath(), data.toPath());
        ShimmyGameData.recover(files, cfg);
        check(save.isFile() && !new File(data, "user/default.cfg").exists() && !previous.exists()
                  && new File(data, "disc.bin").length() == 2,
              "a commit cut off after the swap brings the save over");

        // Cut off while the previous folder was being removed.
        Files.createDirectories(previous.toPath());
        Files.write(new File(previous, "disc.bin").toPath(), new byte[] {1});
        ShimmyGameData.recover(files, cfg);
        check(save.isFile() && !previous.exists(), "the rest of the previous folder goes, the save stays");
        ShimmyGameData.recover(files, cfg);
        check(save.isFile(), "recover without an open commit changes nothing");

        // A link that points nowhere is removed with its folder.
        File stale = ShimmyGameData.begin(files, cfg);
        Files.createSymbolicLink(new File(stale, "link").toPath(), new File("no-such-target").toPath());
        check(ShimmyGameData.begin(files, cfg).list().length == 0, "begin removes a link that points nowhere");
        deleteRecursive(files);
    }

    private static void testMediaCopies() throws IOException {
        File cache = freshDir("cache");
        File a = ShimmyGameData.mediaCopy(cache, "Disc 1 (USA).iso");
        File b = ShimmyGameData.mediaCopy(cache, "../../evil.iso");
        check(a.getParentFile().equals(cache) && a.getName().startsWith(ShimmyGameData.MEDIA_COPY_PREFIX)
                  && a.getName().endsWith("Disc_1__USA_.iso"),
              "a media copy sits in cacheDir under a safe name: " + a.getName());
        check(b.getParentFile().equals(cache) && !b.getName().contains("/"), "a picked name never leaves cacheDir");
        check(ShimmyGameData.mediaCopy(cache, "Disc 1 (USA).iso").equals(a), "the same pick maps to one copy");
        check(!ShimmyGameData.mediaCopy(cache, "Disc_1__USA_.iso").equals(a),
              "two names that read alike once made safe keep two copies");
        Files.write(a.toPath(), new byte[] {1});
        Files.write(b.toPath(), new byte[] {2});
        Files.write(new File(cache, "unrelated.bin").toPath(), new byte[] {3});
        check(ShimmyGameData.clearMediaCopies(cache) == 2, "clear removes every media copy");
        check(new File(cache, "unrelated.bin").isFile(), "unrelated cache files stay");
        deleteRecursive(cache);
    }

    // ---- Setup state ----

    private static ShimmyMediaSelection picks(boolean multi, String... names) {
        ShimmyMediaSelection sel = new ShimmyMediaSelection(multi);
        for (String name : names) {
            boolean pal = name.contains("pal");
            sel.add(name, new File(name), ShimmyMediaExtractor.ValidationResult.ok(
                pal ? "eu" : "us", pal ? "Europe (PAL)" : "North America (US)"));
        }
        return sel;
    }

    private static ShimmyWizardState readyState(ShimmyGameConfig cfg, ShimmyMediaSelection sel) {
        ShimmyWizardState st = new ShimmyWizardState(cfg);
        st.setMediaValidation(sel.displayName(), sel.aggregate());
        st.setRoms(sel);
        return st;
    }

    private static void testWizardState() throws IOException {
        ShimmyGameConfig mw = config(MONKEYWARS_PROPS);
        ShimmyWizardState st = new ShimmyWizardState(mw);
        check(st.getStep() == ShimmyWizardState.Step.WELCOME, "the setup starts at Welcome");
        check(st.isPickEnabled() && !st.canInstall(), "Install waits for valid media");
        check(st.getSupportLink() == null && st.getSuccessText() == null, "no badge and no sentence before setup");

        st.setMediaValidation("bad.bin", ShimmyMediaExtractor.ValidationResult.error("Bad checksum"));
        check(!st.isMediaValid() && !st.canNext() && st.getMediaStatus().equals("Bad checksum"),
              "invalid media blocks Next and shows why");
        st.setMediaValidation("x.z64", null);
        check(st.getMediaStatus().equals("Selected media could not be validated."), "no verdict reads plainly");
        st.setMediaValidation("game_us.z64", ShimmyMediaExtractor.ValidationResult.ok("us", "North America (US)"));
        check(st.isMediaValid() && st.canNext() && st.getEditionKey().equals("us")
                  && st.getMediaStatus().equals("Verified: North America (US)"),
              "valid media enables Next");

        st.beginExtract();
        check(st.getStep() == ShimmyWizardState.Step.INSTALLING && !st.isPickEnabled() && !st.canInstall(),
              "extraction locks the media picker and Install");
        st.updateProgress(140, "Copying");
        check(st.getProgressPercent() == 100 && st.getProgressStage().equals("Copying"), "progress clamps");
        st.finishFailure("Disk full.");
        check(st.getStep() == ShimmyWizardState.Step.OPTIONS && st.canInstall()
                  && st.getErrorMessage().equals("Disk full.") && st.getProgressPercent() == 0,
              "a failed setup returns to Install Options with the error, ready to retry");
        check(st.getSupportLink() == null && st.getSuccessText() == null, "a failed setup shows no badge");
        st.finishFailure(null);
        check(st.getErrorMessage().equals("Setup failed."), "an unnamed failure reads plainly");
        check(ShimmyWizardState.cause(new IOException("Disk full.")).equals("Disk full.")
                  && ShimmyWizardState.cause(new SecurityException()).equals("SecurityException")
                  && ShimmyWizardState.cause(new IOException(" ")).equals("IOException"),
              "a failure without a text names its type");

        st.beginExtract();
        check(st.getErrorMessage().isEmpty(), "a retry clears the old error");
        st.finishSuccess();
        check(st.getStep() == ShimmyWizardState.Step.COMPLETE && st.getProgressPercent() == 100,
              "a finished setup reaches Complete");
        check(!st.isPickEnabled() && !st.canInstall(), "Complete locks the picker and Install");
        check("https://example.org/support".equals(st.getSupportLink()), "Complete shows the port's support link");
        check("MonkeyWars is ready to play.".equals(st.getSuccessText()), "Complete says the game is ready to play");

        boolean refused = false;
        try {
            new ShimmyWizardState(null);
        } catch (IllegalArgumentException expected) {
            refused = true;
        }
        check(refused, "the setup state needs a config");
    }

    // The five steps in order with their titles and Next labels.
    private static void testFiveStepFlow() throws IOException {
        ShimmyWizardState.Step[] steps = ShimmyWizardState.Step.values();
        check(steps.length == 5, "the wizard has five steps");
        String[] titles = {"Welcome", "Parsing", "Install Options", "Installing", "Complete"};
        for (int i = 0; i < 5; i++) {
            check(steps[i].getTitle().equals(titles[i]), "step " + (i + 1) + " is " + titles[i]);
        }
        ShimmyWizardState st = readyState(config(MONKEYWARS_PROPS), picks(false, "game_us.z64"));
        check(st.getStep() == ShimmyWizardState.Step.WELCOME && st.nextLabel().equals("Next") && !st.canBack(),
              "Welcome starts with Next and no Back");
        check(st.next() && st.getStep() == ShimmyWizardState.Step.PARSING, "Next goes to Parsing");
        check(st.canBack() && !st.canNext() && !st.next(), "Parsing has Back and holds Next until parsed");
        st.parseRun();
        check(st.isParseComplete() && st.canNext(), "Parsing completes and opens Next");
        check(st.next() && st.getStep() == ShimmyWizardState.Step.OPTIONS, "Next goes to Install Options");
        check(st.canBack() && st.nextLabel().equals("Install"), "Install Options has Back and Install");
        check(st.next() && st.getStep() == ShimmyWizardState.Step.INSTALLING, "Install goes to Installing");
        check(!st.canBack() && !st.canNext(), "Installing holds Back and Next");

        ShimmyWizardState back = readyState(config(MONKEYWARS_PROPS), picks(false, "game_us.z64"));
        back.next();
        back.parseRun();
        back.next();
        check(back.back() && back.getStep() == ShimmyWizardState.Step.PARSING, "Back goes to Parsing");
        check(back.back() && back.getStep() == ShimmyWizardState.Step.WELCOME, "Back goes to Welcome");
        check(back.getParseLog().isEmpty() && !back.isParseComplete() && back.getParsePercent() == 0,
              "Back to Welcome clears the parse");
    }

    // Each ROM logs its own entries and one bar covers all of them.
    private static void testMultiRomParseLog() throws IOException {
        ShimmyWizardState st = readyState(config(MONKEYWARS_PROPS), picks(true, "parse_us.iso", "parse_pal.iso"));
        check(st.getRomCount() == 2, "two ROMs to parse");
        check(st.next() && st.getParsePercent() == 0 && st.getParseLog().isEmpty(), "Parsing starts empty at 0");
        check(st.parseStep() && st.getParseLog().get(0).text.contains("Loading ROM")
                  && st.getParseLog().get(0).text.contains("parse_us.iso"),
              "the first entry says Loading ROM with the file name");
        check(st.getParsePercent() == 12, "one of eight phases is 12 percent");
        check(st.parseStep() && st.getParseLog().get(1).text.contains("Finding headers"), "second phase finds headers");
        check(st.parseStep() && st.getParseLog().get(2).text.contains("Matching version")
                  && st.getParseLog().get(2).text.contains("North America (US)"),
              "third phase matches the edition");
        check(st.parseStep() && st.getParseLog().get(3).text.contains("Mapping blobs"), "fourth phase maps blobs");
        check(st.getParsePercent() == 50 && !st.isParseComplete() && !st.canNext(), "ROM 1 done is 50 percent");
        check(st.getParseLog().size() == 4 && st.getParseLog().get(3).rom == 0,
              "ROM 1 has four entries and ROM 2 none yet");
        st.parseRun();
        check(st.getParsePercent() == 100 && st.isParseComplete(), "the bar reaches 100 percent");
        check(!st.parseStep(), "no phase runs after the end");
        check(st.getParseLog().size() == 8, "eight entries across both ROMs");
        check(st.getParseLog().get(4).rom == 1 && st.getParseLog().get(4).text.contains("parse_pal.iso")
                  && st.getParseLog().get(6).text.contains("Europe (PAL)"),
              "ROM 2 entries name ROM 2 and its edition");
        String all = st.parseLogText();
        check(all.contains("parse_us.iso") && all.contains("parse_pal.iso") && all.split("\n").length == 8,
              "the textarea text holds one line per entry");
        for (ShimmyWizardState.LogEntry entry : st.getParseLog()) {
            check(entry.text.startsWith(entry.rom == 0 ? "parse_us.iso" : "parse_pal.iso"),
                  "an entry names the ROM it belongs to");
        }
    }

    private static void testOverallProgressMath() throws IOException {
        check(new ShimmyWizardState(config(MONKEYWARS_PROPS)).getParsePercent() == 0, "no ROM is 0 percent");
        for (int n = 1; n <= 3; n++) {
            String[] names = new String[n];
            for (int i = 0; i < n; i++) {
                names[i] = "math_" + i + ".iso";
            }
            ShimmyWizardState st = readyState(config(MONKEYWARS_PROPS), picks(true, names));
            st.next();
            int last = 0;
            for (int phase = 1; phase <= n * 4; phase++) {
                check(st.parseStep(), "a phase runs");
                int want = phase * 100 / (n * 4);
                check(st.getParsePercent() == want && want >= last, "the overall percent is phases done over all");
                last = want;
            }
            check(last == 100 && st.isParseComplete() && st.getParseLog().size() == n * 4,
                  n + " ROMs end at 100 percent with four entries each");
        }
    }

    // A finished extraction moves itself to Complete, where Launch waits.
    private static void testExtractionAutoForward() throws IOException {
        ShimmyWizardState st = readyState(config(MONKEYWARS_PROPS), picks(false, "forward_us.z64"));
        st.next();
        st.parseRun();
        st.next();
        check(st.next() && st.getStep() == ShimmyWizardState.Step.INSTALLING, "Install starts extraction");
        st.updateProgress(60, "Extracting");
        check(st.getStep() == ShimmyWizardState.Step.INSTALLING, "progress alone stays on Installing");
        st.finishSuccess();
        check(st.getStep() == ShimmyWizardState.Step.COMPLETE && st.getProgressPercent() == 100,
              "success forwards to Complete with no tap");
        check(st.nextLabel().equals("Launch") && st.canNext() && !st.canBack(), "Complete offers Launch");
        check(st.next() == false, "Launch is the last step");
    }

    private static void testPlayerFacingCopy() throws IOException {
        String summary = ShimmyCrashReport.summary(null);
        check(summary.equals("The game stopped with an error. A report was saved on this device."),
              "the crash summary is two plain facts");
        check(!summary.contains("unless") && !summary.contains("Nothing is sent") && !summary.contains("anywhere"),
              "the crash summary carries no reassurance filler");
        check(!namesLibrary(summary), "the crash summary never names the library");
        check(!namesLibrary(ShimmyGameConfig.SUPPORT_BADGE_LABEL), "the support badge label never names the library");
        check(ShimmyGameConfig.SUPPORT_BADGE_LABEL.equals("Support me on Ko-fi"),
              "the support badge's accessible name is its text");
        check(ShimmyGameConfig.SUPPORT_BADGE_ASSET.equals("shimmy-kofi-badge.png"),
              "the support badge ships as a game asset");
        check(ShimmyGameConfig.SUPPORT_BADGE_WIDTH_DP == 197 && ShimmyGameConfig.SUPPORT_BADGE_HEIGHT_DP == 28,
              "the support badge keeps the SVG size");
        ShimmyWizardState st = new ShimmyWizardState(config(DUTYFREE_PROPS));
        for (ShimmyWizardState.Step step : ShimmyWizardState.Step.values()) {
            check(!namesLibrary(step.getTitle()), "step titles never name the library: " + step.getTitle());
        }
        st.setMediaValidation("d.iso", ShimmyMediaExtractor.ValidationResult.ok());
        st.beginExtract();
        st.finishSuccess();
        check(!namesLibrary(st.getSuccessText()), "the success sentence never names the library");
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
        check(new File(dir, "pending-5.crash.unreadable").isFile(), "a torn record is set aside");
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

    // ---- Media selection and extraction ----

    private static void testMediaSelection() {
        File a = new File("a.z64");
        File b = new File("b.z64");
        ShimmyMediaSelection single = new ShimmyMediaSelection(false);
        check(!single.isValid() && single.aggregate().errorMessage.equals("No media selected."), "empty selection");
        single.add("a.z64", a, ShimmyMediaExtractor.ValidationResult.ok("us", "US 1.0"));
        single.add("b.z64", b, ShimmyMediaExtractor.ValidationResult.ok("eu", "EU 1.0"));
        check(single.items().size() == 1 && single.files().get(0) == b, "single media replaces the pick");
        check(single.aggregate().editionKey.equals("eu"), "single aggregate is the one verdict");

        ShimmyMediaSelection multi = new ShimmyMediaSelection(true);
        multi.add("a.z64", a, ShimmyMediaExtractor.ValidationResult.ok("us", "US 1.0"));
        multi.add("b.z64", b, ShimmyMediaExtractor.ValidationResult.ok("eu", ""));
        check(multi.items().size() == 2 && multi.isValid(), "multi media appends picks");
        ShimmyMediaExtractor.ValidationResult agg = multi.aggregate();
        check(agg.valid && agg.editionKey.equals("us,eu"), "multi aggregate joins keys with commas");
        check(agg.editionLabel.equals("US 1.0, b.z64"), "multi aggregate joins labels, name for a blank label");
        check(multi.describe().equals("a.z64 - US 1.0\nb.z64 - verified"), "multi list lines");
        check(multi.displayName().equals("a.z64, b.z64"), "multi display name");

        multi.add("a.z64", a, ShimmyMediaExtractor.ValidationResult.error("Bad dump."));
        check(multi.items().size() == 2 && !multi.isValid(), "a re-pick of the same name replaces it");
        check(multi.aggregate().errorMessage.equals("a.z64: Bad dump."), "the refused pick names itself");
        check(multi.describe().startsWith("a.z64 - Bad dump."), "the list shows why a pick was refused");
        multi.clear();
        check(multi.isEmpty() && !multi.isValid(), "Clear empties the list");
    }

    /** Records every call a single file extractor gets. */
    private static final class RecordingExtractor implements ShimmyMediaExtractor {
        final List<String> calls = new ArrayList<>();

        @Override
        public ValidationResult validateMedia(File sourceFile) {
            return ValidationResult.ok("k", "Label");
        }

        @Override
        public void extractMedia(File sourceFile, File stageDir, String expectedEdition, ProgressListener progress) {
            calls.add(sourceFile.getName() + "@" + expectedEdition);
            if (progress != null) {
                progress.onProgress(0, "start " + sourceFile.getName());
                progress.onProgress(50, "half " + sourceFile.getName());
                progress.onProgress(100, "done " + sourceFile.getName());
            }
        }
    }

    private static void testMultiFileExtractor() throws IOException {
        RecordingExtractor ex = new RecordingExtractor();
        List<File> files = Arrays.asList(new File("one.z64"), new File("two.z64"), new File("three.z64"));
        final List<Integer> pcts = new ArrayList<>();
        final List<String> stages = new ArrayList<>();
        ex.extractMediaSet(files, new File("stage"), "a,b,c", (pct, stage) -> {
            pcts.add(pct);
            stages.add(stage);
        });
        check(ex.calls.equals(Arrays.asList("one.z64@a", "two.z64@b", "three.z64@c")),
              "the default set extraction runs each file with its own edition key");
        check(pcts.get(0) == 0 && pcts.get(pcts.size() - 1) == 100, "set progress spans 0 to 100");
        boolean rising = true;
        for (int i = 1; i < pcts.size(); i++) {
            rising &= pcts.get(i) >= pcts.get(i - 1);
        }
        check(rising, "set progress never goes back");
        check(pcts.contains(50) && stages.contains("half two.z64"), "the middle file owns the middle third");

        ex.calls.clear();
        ex.extractMediaSet(Arrays.asList(new File("x.iso"), new File("y.iso")), new File("stage"), "us", null);
        check(ex.calls.equals(Arrays.asList("x.iso@us", "y.iso@us")),
              "a single key that does not split per file goes to every file");

        boolean empty = false;
        try {
            ex.extractMediaSet(Collections.<File>emptyList(), new File("stage"), "", null);
        } catch (IOException expected) {
            empty = expected.getMessage().contains("at least one");
        }
        check(empty, "an empty set is refused");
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
            File extractor = new File(dir, "libextract.so");
            Files.write(extractor.toPath(), new byte[3333]);
            File props = new File(dir, "g.properties");
            Files.write(props.toPath(), "gameId=g\n".getBytes(StandardCharsets.UTF_8));
            File docs = new File(dir, "docs");
            new File(docs, "sub").mkdirs();
            Files.write(new File(docs, "readme.txt").toPath(), new byte[777]);
            Files.write(new File(docs, "sub/b.txt").toPath(), new byte[3]);
            File unsigned = new File(dir, "unsigned.apk");

            List<String> a = ShimmyApkPack.run(new String[] {"assemble", "--base", base.getPath(),
                "--out", unsigned.getPath(), "--dex", dex.getPath(),
                "--lib", "arm64-v8a=" + extractor.getPath(), "--lib", "arm64-v8a=" + so.getPath(),
                "--lib", "arm64-v8a=" + so.getPath(), "--lib", "x86_64=" + so.getPath(),
                "--asset", "shimmy-game.properties=" + props.getPath(), "--asset-dir", "docs=" + docs.getPath()});
            check(a.get(0).contains("(10 entries)"), "one assembly holds base, DEX, libraries and assets: " + a);
            String[] want = {"--entry", "classes.dex", "--entry", "lib/arm64-v8a/libgame.so",
                "--entry", "lib/arm64-v8a/libextract.so", "--entry", "lib/x86_64/libgame.so",
                "--entry", "assets/shimmy-game.properties", "--entry", "assets/docs/sub/b.txt"};
            List<String> v = ShimmyApkPack.run(concat(new String[] {"verify", "--apk", unsigned.getPath()}, want));
            check(v.get(0).startsWith("verified ") && v.get(0).contains("10 entries"), "assembled APK verifies: " + v);

            try (ZipFile zf = new ZipFile(unsigned)) {
                check(zf.getEntry("lib/arm64-v8a/libextract.so").getMethod() == ZipEntry.STORED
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
                      && offsets.get("lib/arm64-v8a/libextract.so") % ShimmyApkPack.ALIGN_LIB == 0,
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
        String setup = activity(body, "io.shimmy.installer.ShimmySetupActivity");
        check(setup.contains("android:exported=\"false\"") && setup.contains("@style/Theme.Shimmy.DayNight"),
              "the setup is private and uses the Material 3 DayNight theme");
        check(setup.contains("orientation") && setup.contains("screenSize"),
              "the setup survives rotation without losing a running extraction");
        String game = activity(body, "@SHIMMY_GAME_ACTIVITY@");
        check(game.contains("android:exported=\"false\"") && game.contains("@SHIMMY_GAME_ACTIVITY_META@"),
              "the game Activity is private and takes its library meta-data");
        String crash = activity(body, "io.shimmy.installer.ShimmyCrashReportActivity");
        check(crash.contains("android:exported=\"false\""), "the crash report stays private");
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
                                         "ShimmyVersion"}) {
            check(!new File(javaDir, gone + ".java").exists(), gone + " is deleted");
        }
        check(new File(javaDir, "ShimmySetupActivity.java").isFile(), "the setup Activity ships in the kit");

        List<File> sources = new ArrayList<>();
        collectSources(new File(root, "android/java"), sources);
        collectSources(new File(root, "android/sdl"), sources);
        collectSources(new File(root, "android/templates"), sources);
        collectSources(new File(root, "android/res"), sources);
        collectSources(new File(root, "android/tools"), sources);
        sources.add(new File(root, "cmake/ShimmyAndroidApk.cmake"));
        sources.add(new File(root, "CMakeLists.txt"));
        sources.add(new File(root, "include/shimmy/android_jni.h"));
        check(sources.size() > 15, "the Android sources are found: " + sources.size());
        String[] banned = {
            "REQUEST_INSTALL_PACKAGES", "REQUEST_DELETE_PACKAGES", "PackageInstaller", "ACTION_INSTALL_PACKAGE",
            "ACTION_DELETE", "ACTION_UNINSTALL_PACKAGE", "application/vnd.android.package-archive",
            "profileable", "debuggable", "testOnly", "isDebuggable", "FLAG_DEBUGGABLE",
            "ShimmyLocalSigningKey", "ShimmyApkV2Signer", "ShimmyApkZipBuilder", "ShimmyApkFileProvider",
            "ShimmyGameApk", "ShimmyUninstallActivity", "ShimmyUninstallPlan", "ShimmyInstallerActivity",
            "ShimmyAndroidConfig", "ShimmyVersion", "AndroidManifest.installer", "game-template.apk",
            "GAME_TEMPLATE_OUTPUT", "INSTALLER_PACKAGE_ID", "GENERATED_KEY", "nativeExtractIconPng",
            "ShimmyAndroidIcon", "unpackAssetDir"};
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

    // ---- JNI fixture ----

    /** Runs the C fixture built on android_jni.h through ShimmyNativeExtractor. */
    private static void testNativeExtractorFixture() throws IOException {
        File dir = Files.createTempDirectory("shimmy_jni_").toFile();
        try {
            ShimmyNativeExtractor ex = new ShimmyNativeExtractor("shimmy_jni_fixture");
            File good1 = new File(dir, "one.z64");
            File good2 = new File(dir, "two.z64");
            File bad = new File(dir, "notes.txt");
            File broken = new File(dir, "broken.z64");
            Files.write(good1.toPath(), "GOOD:us:US 1.0\n".getBytes(StandardCharsets.UTF_8));
            Files.write(good2.toPath(), "GOOD:eu:EU 1.1".getBytes(StandardCharsets.UTF_8));
            Files.write(bad.toPath(), "hello".getBytes(StandardCharsets.UTF_8));
            Files.write(broken.toPath(), "GOOD:jp:JP FAIL".getBytes(StandardCharsets.UTF_8));

            ShimmyMediaExtractor.ValidationResult ok = ex.validateMedia(good1);
            check(ok.valid && ok.editionKey.equals("us") && ok.editionLabel.equals("US 1.0"),
                  "native validate fills the edition");
            ShimmyMediaExtractor.ValidationResult no = ex.validateMedia(bad);
            check(!no.valid && no.errorMessage.equals("Not a fixture dump: notes.txt"),
                  "native validate passes the C error through: " + no.errorMessage);
            check(!ex.validateMedia(new File(dir, "absent.z64")).valid, "a missing file is refused before C");

            // The setup path: extract into the partial folder, then commit it as the game data folder.
            File files = new File(dir, "files");
            ShimmyGameConfig cfg = config(MONKEYWARS_PROPS + "dataMarkerFile=packs/ROMS\n");
            File stage = ShimmyGameData.begin(files, cfg);
            final List<Integer> pcts = new ArrayList<>();
            final List<String> stages = new ArrayList<>();
            ex.extractMediaSet(Arrays.asList(good1, good2), stage, "us,eu", (pct, s) -> {
                pcts.add(pct);
                stages.add(s);
            });
            check(new File(stage, "packs/0.bin").isFile() && new File(stage, "packs/1.bin").isFile(),
                  "native extraction writes every file of the set");
            String roms = read(new File(stage, "packs/ROMS"));
            check(roms.equals("edition=us,eu\none.z64\ntwo.z64\n"), "native extraction sees paths and edition: " + roms);
            check(pcts.equals(Arrays.asList(0, 50, 100)) && stages.get(2).equals("Dumps copied"),
                  "C progress reaches the Java listener: " + pcts);
            ShimmyGameData.commit(files, cfg, "2.0.0");
            check(ShimmyGameData.isReady(files, cfg) && new File(files, "game/packs/1.bin").isFile(),
                  "the extracted data is committed into filesDir/game");
            stage.mkdirs();

            boolean failed = false;
            try {
                ex.extractMediaSet(Arrays.asList(good1, broken), stage, "", null);
            } catch (IOException expected) {
                failed = expected.getMessage().equals("Dump broken.z64 is damaged.");
            }
            check(failed, "a C extraction error becomes the IOException message");

            boolean stopped = false;
            try {
                ex.extractMediaSet(Collections.singletonList(good1), stage, "", (pct, s) -> {
                    throw new IllegalStateException("Setup was closed.");
                });
            } catch (IllegalStateException expected) {
                stopped = expected.getMessage().equals("Setup was closed.");
            }
            check(stopped, "a closed setup stops C extraction and the exception reaches Java");

            ex.extractMedia(good2, stage, "eu", null);
            check(read(new File(stage, "packs/ROMS")).equals("edition=eu\ntwo.z64\n"),
                  "single file extraction runs through the set entry point");
        } finally {
            deleteRecursive(dir);
        }
    }
}
