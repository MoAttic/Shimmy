// SPDX-License-Identifier: MIT
import io.shimmy.installer.ShimmyAndroidConfig;
import io.shimmy.installer.ShimmyApkPack;
import io.shimmy.installer.ShimmyApkV2Signer;
import io.shimmy.installer.ShimmyApkZipBuilder;
import io.shimmy.installer.ShimmyCrashReport;
import io.shimmy.installer.ShimmyCrashStore;
import io.shimmy.installer.ShimmyGameConfig;
import io.shimmy.installer.ShimmyMediaSelection;
import io.shimmy.installer.ShimmyNativeExtractor;
import io.shimmy.installer.ShimmyUninstallPlan;
import io.shimmy.installer.ShimmyLocalSigningKey;
import io.shimmy.installer.ShimmyMediaExtractor;
import io.shimmy.installer.ShimmyVersion;
import io.shimmy.installer.ShimmyWizardState;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.zip.CRC32;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;
import java.util.zip.ZipInputStream;

/**
 * Pure-JVM unit tests for Shimmy's Android helper classes (zero Gradle, zero AndroidX).
 */
public final class ShimmyAndroidTests {
    private static int passed = 0;

    private static void check(boolean cond, String msg) {
        if (!cond) {
            throw new AssertionError("FAIL: " + msg);
        }
        passed++;
    }

    private static void testVersionCompare() {
        ShimmyVersion.Summary s;

        s = ShimmyVersion.compare(null, "1.0.0");
        check(s.relation == ShimmyVersion.Relation.FRESH && s.tone == ShimmyVersion.Tone.POSITIVE,
              "fresh install is positive");

        s = ShimmyVersion.compare("1.0.0", "1.1.0");
        check(s.relation == ShimmyVersion.Relation.UPGRADE && s.tone == ShimmyVersion.Tone.POSITIVE,
              "minor upgrade is positive");

        s = ShimmyVersion.compare("1.0.3+10.gaaa", "1.0.3+15.gbbb");
        check(s.relation == ShimmyVersion.Relation.UPGRADE && s.tone == ShimmyVersion.Tone.POSITIVE,
              "commit count upgrade is positive");

        s = ShimmyVersion.compare("0.9.0-rc.1", "0.9.0");
        check(s.relation == ShimmyVersion.Relation.UPGRADE && s.tone == ShimmyVersion.Tone.POSITIVE,
              "prerelease to stable upgrade");

        s = ShimmyVersion.compare("1.2.0", "1.2.0");
        check(s.relation == ShimmyVersion.Relation.SAME && s.tone == ShimmyVersion.Tone.NEUTRAL,
              "same version is neutral");

        s = ShimmyVersion.compare("2.0.0", "1.9.9");
        check(s.relation == ShimmyVersion.Relation.DOWNGRADE && s.tone == ShimmyVersion.Tone.WARNING,
              "downgrade is warning");
    }

    private static void testPrereleaseOrdering() {
        check(ShimmyVersion.compare("0.1.0-beta.2", "0.1.0-beta.10").relation == ShimmyVersion.Relation.UPGRADE,
              "beta.2 sorts below beta.10");
        check(ShimmyVersion.compare("0.1.0-beta.10", "0.1.0-beta.2").relation == ShimmyVersion.Relation.DOWNGRADE,
              "beta.10 sorts above beta.2");
        check(ShimmyVersion.compare("1.0.0-alpha.1", "1.0.0-alpha.beta").relation == ShimmyVersion.Relation.UPGRADE,
              "numeric identifier sorts below alphanumeric");
        check(ShimmyVersion.compare("1.0.0-alpha.beta", "1.0.0-alpha.1").relation == ShimmyVersion.Relation.DOWNGRADE,
              "alphanumeric identifier sorts above numeric");
        check(ShimmyVersion.compare("1.0.0-rc.1", "1.0.0-rc.1.0").relation == ShimmyVersion.Relation.UPGRADE,
              "shorter prefix sorts lower");
        check(ShimmyVersion.compare("1.0.0-rc.1.0", "1.0.0-rc.1").relation == ShimmyVersion.Relation.DOWNGRADE,
              "longer set sorts higher when prefix equal");
        check(ShimmyVersion.compare("1.0.0-alpha", "1.0.0-alpha.1").relation == ShimmyVersion.Relation.UPGRADE,
              "alpha sorts below alpha.1");
        check(ShimmyVersion.compare("1.0.0-alpha.9", "1.0.0-beta").relation == ShimmyVersion.Relation.UPGRADE,
              "alpha.9 sorts below beta");
        check(ShimmyVersion.compare("1.0.0-beta.11", "1.0.0-rc.1").relation == ShimmyVersion.Relation.UPGRADE,
              "beta.11 sorts below rc.1");
        check(ShimmyVersion.compare("1.0.0-beta.99999999999999999999999",
                                    "1.0.0-beta.100000000000000000000000").relation
                  == ShimmyVersion.Relation.UPGRADE,
              "huge numeric identifiers compare without overflow");
        check(ShimmyVersion.compare("1.0.0-beta.2", "1.0.0-beta.2").relation == ShimmyVersion.Relation.SAME,
              "equal prerelease is same");
    }

    private static void fillPseudoRandom(File f, long bytes, long seed) throws IOException {
        byte[] buf = new byte[65536];
        long state = seed;
        try (FileOutputStream out = new FileOutputStream(f)) {
            long left = bytes;
            while (left > 0) {
                int n = (int) Math.min((long) buf.length, left);
                for (int i = 0; i < n; ++i) {
                    state = state * 6364136223846793005L + 1442695040888963407L;
                    buf[i] = (byte) (state >>> 56);
                }
                out.write(buf, 0, n);
                left -= n;
            }
        }
    }

    private static long crcOfFile(File f) throws IOException {
        CRC32 crc = new CRC32();
        byte[] buf = new byte[65536];
        try (FileInputStream in = new FileInputStream(f)) {
            int n;
            while ((n = in.read(buf)) >= 0) {
                crc.update(buf, 0, n);
            }
        }
        return crc.getValue();
    }

    /**
     * Builds a file-backed APK with multi-megabyte entries, signs it, and checks the result.
     * Nothing here holds an entry in memory, so it also runs under a tiny heap.
     */
    private static void runStreamingScenario(File dir, long assetBytes) throws Exception {
        File soFile = new File(dir, "libbig.so");
        File pakFile = new File(dir, "disc.pak");
        File textFile = new File(dir, "notes.txt");
        fillPseudoRandom(soFile, 3L * 1024 * 1024 + 123, 11L);
        fillPseudoRandom(pakFile, assetBytes, 22L);
        try (FileOutputStream out = new FileOutputStream(textFile)) {
            byte[] line = "compressible line of text for deflate\n".getBytes(StandardCharsets.UTF_8);
            for (int i = 0; i < 100000; ++i) {
                out.write(line);
            }
        }

        File unsigned = new File(dir, "stream_unsigned.apk");
        new ShimmyApkZipBuilder()
            .addDeflatedEntry("AndroidManifest.xml", "MANIFEST".getBytes(StandardCharsets.UTF_8))
            .addFile("lib/arm64-v8a/libbig.so", soFile, true)
            .addFile("assets/disc.pak", pakFile, true)
            .addFile("assets/notes.txt", textFile, false)
            .writeTo(unsigned);

        check(ShimmyApkZipBuilder.verifyEntryAlignment(unsigned, "lib/arm64-v8a/libbig.so", 16384),
              "streamed native lib is 16 KiB aligned");
        check(ShimmyApkZipBuilder.verifyEntryAlignment(unsigned, "assets/disc.pak", 16384),
              "streamed stored asset is 16 KiB aligned");

        try (ZipFile zf = new ZipFile(unsigned)) {
            ZipEntry pak = zf.getEntry("assets/disc.pak");
            check(pak != null && pak.getMethod() == ZipEntry.STORED && pak.getSize() == assetBytes,
                  "streamed asset stored with exact length");
            check(pak.getCrc() == crcOfFile(pakFile), "streamed asset CRC matches source file");
            ZipEntry txt = zf.getEntry("assets/notes.txt");
            check(txt != null && txt.getMethod() == ZipEntry.DEFLATED && txt.getCompressedSize() < txt.getSize() / 4,
                  "streamed text entry is deflated");
            check(txt.getCrc() == crcOfFile(textFile), "deflated entry CRC matches source file");
            byte[] buf = new byte[65536];
            for (String name : new String[] { "lib/arm64-v8a/libbig.so", "assets/disc.pak", "assets/notes.txt" }) {
                long total = 0L;
                try (InputStream in = zf.getInputStream(zf.getEntry(name))) {
                    int n;
                    while ((n = in.read(buf)) >= 0) {
                        total += n;
                    }
                }
                check(total == zf.getEntry(name).getSize(), "entry reads back in full with valid CRC: " + name);
            }
        }

        ShimmyLocalSigningKey key = ShimmyLocalSigningKey.generate("Stream Test");
        File signed = new File(dir, "stream_signed.apk");
        ShimmyApkV2Signer.sign(unsigned, signed, key);
        check(ShimmyApkV2Signer.verifyV2(signed), "streamed APK passes v2 verification");
        check(ShimmyApkZipBuilder.verifyEntryAlignment(signed, "lib/arm64-v8a/libbig.so", 16384),
              "streamed native lib stays 16 KiB aligned after signing");
        check(ShimmyApkZipBuilder.verifyEntryAlignment(signed, "assets/disc.pak", 16384),
              "streamed asset stays 16 KiB aligned after signing");
        try (ZipFile zf = new ZipFile(signed)) {
            check(zf.getEntry("assets/disc.pak").getCrc() == crcOfFile(pakFile),
                  "signed APK still opens as a ZIP with intact entries");
        }

        long pakOffset = ShimmyApkZipBuilder.findEntryDataOffset(signed, "assets/disc.pak");
        try (RandomAccessFile raf = new RandomAccessFile(signed, "rw")) {
            long at = pakOffset + assetBytes / 2;
            raf.seek(at);
            int b = raf.read();
            raf.seek(at);
            raf.write(b ^ 0x01);
        }
        check(!ShimmyApkV2Signer.verifyV2(signed), "tampering a byte in a streamed chunk fails verification");
    }

    private static void testStreamingBuildAndSign() throws Exception {
        File tmpDir = Files.createTempDirectory("shimmy_stream_test_").toFile();
        try {
            runStreamingScenario(tmpDir, 9L * 1024 * 1024 + 4567);
        } finally {
            deleteRecursive(tmpDir);
        }
    }

    /** Re-runs the streaming scenario in a child JVM with an 8 MiB heap cap to prove O(1) memory. */
    private static void testStreamingUnderSmallHeap() throws Exception {
        File tmpDir = Files.createTempDirectory("shimmy_stream_heap_").toFile();
        try {
            String javaBin = System.getProperty("java.home") + File.separator + "bin" + File.separator + "java";
            ProcessBuilder pb = new ProcessBuilder(javaBin, "-Xmx8m", "-cp", System.getProperty("java.class.path"),
                                                   "ShimmyAndroidTests", "--stream-child", tmpDir.getAbsolutePath());
            pb.redirectErrorStream(true);
            pb.redirectOutput(new File(tmpDir, "child.log"));
            int rc = pb.start().waitFor();
            String log = new String(Files.readAllBytes(new File(tmpDir, "child.log").toPath()),
                                    StandardCharsets.UTF_8);
            check(rc == 0, "streaming build and sign succeeds under -Xmx8m: " + log);
        } finally {
            deleteRecursive(tmpDir);
        }
    }

    private static ShimmyAndroidConfig makeSampleConfig() {
        ShimmyMediaExtractor dummyExtractor = new ShimmyMediaExtractor() {
            @Override
            public ValidationResult validateMedia(File sourceFile) {
                return ValidationResult.ok("us", "North America (US)");
            }

            @Override
            public void extractMedia(File sourceFile, File stageDir, String expectedEdition,
                                     ProgressListener progress) {
            }
        };
        return new ShimmyAndroidConfig.Builder()
            .gameId("samplegame")
            .title("Sample Game")
            .installerPackageId("io.example.samplegame.installer")
            .gamePackageId("io.example.samplegame")
            .targetVersion("1.2.0")
            .accentRgb(0xF04820)
            .mediaLabel("ROM files")
            .mediaExtensions(".z64", "v64", ".iso")
            .logoAsset("brand/logo.png")
            .templateApkAsset("template/samplegame_base.apk")
            .extractor(dummyExtractor)
            .build();
    }

    private static void testAndroidConfig() {
        ShimmyAndroidConfig cfg = makeSampleConfig();
        check(cfg.getGameId().equals("samplegame"), "config gameId");
        check(cfg.getAccentArgb() == 0xFFF04820, "config ARGB accent");
        check(cfg.getFileProviderAuthority().equals("io.example.samplegame.installer.shimmy.apkprovider"),
              "config file provider authority");
        check(cfg.matchesMediaFilename("ROM.Z64"), "config matches .Z64 case-insensitively");
        check(cfg.matchesMediaFilename("disc.iso"), "config matches .iso");
        check(!cfg.matchesMediaFilename("notes.txt"), "config rejects non-media extension");

        boolean rejectedSamePkg = false;
        try {
            new ShimmyAndroidConfig.Builder()
                .gameId("dup")
                .title("Dup")
                .installerPackageId("io.example.same")
                .gamePackageId("io.example.same")
                .targetVersion("1.0.0")
                .templateApkAsset("base.apk")
                .extractor(cfg.getExtractor())
                .build();
        } catch (IllegalArgumentException expected) {
            rejectedSamePkg = true;
        }
        check(rejectedSamePkg, "config enforces distinct installer and game package IDs");
    }

    private static boolean namesLibrary(String s) {
        return s != null && s.toLowerCase(java.util.Locale.ROOT).contains("shimmy");
    }

    private static void testPlayerFacingCopy() {
        String summary = ShimmyCrashReport.summary(null);
        check(summary.equals("The game stopped with an error. A report was saved on this device."),
              "the crash summary is two plain facts");
        check(!summary.contains("unless") && !summary.contains("Nothing is sent") && !summary.contains("anywhere"),
              "the crash summary carries no reassurance filler");
        check(!namesLibrary(summary), "the crash summary never names the library");
        check(!namesLibrary(ShimmyLocalSigningKey.FALLBACK_COMMON_NAME), "the signing fallback never names the library");
        check(!namesLibrary(ShimmyAndroidConfig.SUPPORT_BADGE_LABEL), "the support badge label never names the library");
        check(ShimmyAndroidConfig.SUPPORT_BADGE_LABEL.equals("Support me on Ko-fi"),
              "the support badge's accessible name is its text");
        check(ShimmyAndroidConfig.SUPPORT_BADGE_ASSET.equals("shimmy-kofi-badge.png"),
              "the support badge ships as an installer asset");
        check(ShimmyAndroidConfig.SUPPORT_BADGE_WIDTH_DP == 197 && ShimmyAndroidConfig.SUPPORT_BADGE_HEIGHT_DP == 28,
              "the support badge keeps the SVG size");
        check(!namesLibrary(ShimmyWizardState.Step.FINISH.getTitle()), "step titles never name the library");
    }

    private static void testHeaderIconAsset() {
        ShimmyAndroidConfig plain = makeSampleConfig();
        ShimmyAndroidConfig.Builder b = new ShimmyAndroidConfig.Builder()
            .gameId("icons")
            .title("Icons")
            .installerPackageId("io.example.icons.installer")
            .gamePackageId("io.example.icons")
            .targetVersion("1.0.0")
            .templateApkAsset("base.apk")
            .extractor(plain.getExtractor());
        ShimmyAndroidConfig none = b.build();
        check(none.headerIconAsset(false) == null && none.headerIconAsset(true) == null,
              "no icon asset leaves the accent square");
        ShimmyAndroidConfig logoOnly = b.logoAsset("installer_icon.png").build();
        check("installer_icon.png".equals(logoOnly.headerIconAsset(false))
                  && "installer_icon.png".equals(logoOnly.headerIconAsset(true)),
              "the installer icon serves both headers when it is the only one");
        ShimmyAndroidConfig both = b.gameIconAsset("game_icon.png").build();
        check("installer_icon.png".equals(both.headerIconAsset(false)), "the installer header picks the installer icon");
        check("game_icon.png".equals(both.headerIconAsset(true)), "the uninstaller header picks the game icon");
        ShimmyAndroidConfig gameOnly = b.logoAsset(" ").build();
        check("game_icon.png".equals(gameOnly.headerIconAsset(false)), "a blank installer icon falls back to the game icon");
    }

    private static void testSupportUrl() {
        check(ShimmyAndroidConfig.DEFAULT_SUPPORT_URL.equals("https://ko-fi.com/moalawi"),
              "default support page is ko-fi");
        ShimmyAndroidConfig cfg = makeSampleConfig();
        check(cfg.getSupportUrl().equals(ShimmyAndroidConfig.DEFAULT_SUPPORT_URL),
              "a port without supportUrl links the default page");

        ShimmyAndroidConfig blank = new ShimmyAndroidConfig.Builder()
            .gameId("blank")
            .title("Blank")
            .installerPackageId("io.example.blank.installer")
            .gamePackageId("io.example.blank")
            .targetVersion("1.0.0")
            .templateApkAsset("base.apk")
            .extractor(cfg.getExtractor())
            .supportUrl("   ")
            .build();
        check(blank.getSupportUrl().equals(ShimmyAndroidConfig.DEFAULT_SUPPORT_URL),
              "a blank supportUrl keeps the default page");

        ShimmyAndroidConfig custom = new ShimmyAndroidConfig.Builder()
            .gameId("custom")
            .title("Custom")
            .installerPackageId("io.example.custom.installer")
            .gamePackageId("io.example.custom")
            .targetVersion("1.0.0")
            .templateApkAsset("base.apk")
            .extractor(cfg.getExtractor())
            .supportUrl("https://example.org/support-custom")
            .build();
        check(custom.getSupportUrl().equals("https://example.org/support-custom"), "supportUrl overrides the default");

        check(ShimmyAndroidConfig.DEFAULT_SUPPORT_URL.equals(cfg.supportLinkAfterUninstall(0)),
              "a clean uninstall shows the support link");
        check(cfg.supportLinkAfterUninstall(2) == null, "a partial uninstall shows no support link");
        check("https://example.org/support-custom".equals(custom.supportLinkAfterUninstall(0)),
              "the uninstall link follows supportUrl");

        ShimmyWizardState st = new ShimmyWizardState(custom);
        check(st.getSupportLink() == null, "no support link before the build");
        st.setMediaValidation("game.z64", ShimmyMediaExtractor.ValidationResult.ok());
        st.beginBuild();
        check(st.getSupportLink() == null, "no support link while building");
        st.finishBuildFailure("disk full");
        check(st.getStep() == ShimmyWizardState.Step.FINISH && st.getSupportLink() == null,
              "a failed build shows no support link");
        check(st.getSuccessText() == null, "a failed build has no success sentence");
        st.finishBuildSuccess("/tmp/custom.apk");
        check("https://example.org/support-custom".equals(st.getSupportLink()),
              "a successful build shows the support link");
        check(st.getSuccessText() == null, "no success sentence until the game is on the device");
        st.setGameInstalled(true);
        check("Custom has been successfully installed.".equals(st.getSuccessText()),
              "Finish says the game has been successfully installed");
        check(!namesLibrary(st.getSuccessText()), "the success sentence never names the library");
    }

    private static void testWizardState() {
        ShimmyAndroidConfig cfg = makeSampleConfig();
        ShimmyWizardState st = new ShimmyWizardState(cfg);

        check(st.getStep() == ShimmyWizardState.Step.SELECT_MEDIA, "initial step SELECT_MEDIA");
        check(!st.canGoBack(), "cannot go back from initial step");
        check(!st.canGoNext(), "cannot advance without valid media");

        st.setInstalledVersion("1.0.0");
        check(st.getVersionSummary().relation == ShimmyVersion.Relation.UPGRADE, "upgrade detected");

        st.setMediaValidation("bad.bin", ShimmyMediaExtractor.ValidationResult.error("Bad checksum"));
        check(!st.isMediaValid() && !st.canGoNext(), "invalid media blocks Next");

        st.setMediaValidation("game_us.z64", ShimmyMediaExtractor.ValidationResult.ok("us", "North America (US)"));
        check(st.isMediaValid() && st.getEditionKey().equals("us"), "valid media sets edition");
        check(st.goNext() && st.getStep() == ShimmyWizardState.Step.OPTIONS, "step -> OPTIONS");
        check(st.goNext() && st.getStep() == ShimmyWizardState.Step.READY, "step -> READY");
        check(st.goBack() && st.getStep() == ShimmyWizardState.Step.OPTIONS, "step <- OPTIONS");

        st.beginBuild();
        check(st.getStep() == ShimmyWizardState.Step.INSTALLING && !st.canGoNext(), "step -> INSTALLING");
        st.updateProgress(55, "Packaging...");
        check(st.getProgressPercent() == 55, "progress updated");

        st.finishBuildSuccess("/tmp/sample.apk");
        check(st.getStep() == ShimmyWizardState.Step.FINISH && st.isBuildSucceeded(), "step -> FINISH success");
        check(ShimmyAndroidConfig.DEFAULT_SUPPORT_URL.equals(st.getSupportLink()), "FINISH success shows the ko-fi link");
    }

    private static void testUninstallButtonOffer() {
        ShimmyWizardState st = new ShimmyWizardState(makeSampleConfig());
        check(!st.isUninstallOffered() && !st.isUninstallEnabled(), "no game package, no Uninstall button");

        st.setInstalledVersion("1.0.0");
        st.setGameInstalled(true);
        check(st.isUninstallOffered() && st.isUninstallEnabled(), "game package present shows Uninstall");

        st.setInstalledVersion(null);
        check(st.isUninstallOffered(), "a game package with no versionName still shows Uninstall");

        st.setMediaValidation("game_us.z64", ShimmyMediaExtractor.ValidationResult.ok("us", "US"));
        st.beginBuild();
        check(st.isUninstallOffered() && !st.isUninstallEnabled(), "Uninstall shows but waits while a build runs");
        st.finishBuildSuccess("/tmp/sample.apk");
        check(st.isUninstallEnabled(), "Uninstall takes a tap once the build ends");

        st.setGameInstalled(false);
        check(!st.isUninstallOffered() && !st.isUninstallEnabled(), "game package gone hides Uninstall");
    }

    /**
     * The installer starts the uninstall Activity with ShimmyUninstallPlan.ACTION_OPEN scoped to its
     * own package. The manifest template must give that Activity the same action, unexported.
     */
    private static void testUninstallIntentMatchesManifest() throws IOException {
        String path = System.getProperty("shimmy.installer.manifest");
        check(path != null && new File(path).isFile(), "shimmy.installer.manifest names the installer template");
        String xml = new String(Files.readAllBytes(new File(path).toPath()), StandardCharsets.UTF_8);
        int start = xml.indexOf("android:name=\"@SHIMMY_UNINSTALL_ACTIVITY@\"");
        check(start >= 0, "manifest template declares the uninstall Activity");
        int end = xml.indexOf("</activity>", start);
        int nextActivity = xml.indexOf("<activity", start);
        check(end > start && (nextActivity < 0 || end < nextActivity), "uninstall Activity carries a body");
        String block = xml.substring(start, end);
        check(ShimmyUninstallPlan.ACTION_OPEN.equals("io.shimmy.installer.action.UNINSTALL"), "uninstall action name");
        check(block.contains("<action android:name=\"" + ShimmyUninstallPlan.ACTION_OPEN + "\" />"),
              "uninstall Activity answers ACTION_OPEN");
        check(block.contains("android.intent.category.DEFAULT"), "uninstall filter takes startActivity");
        check(block.contains("android:exported=\"false\""), "uninstall Activity stays unexported");
        check(!block.contains("android.intent.category.LAUNCHER"), "uninstall Activity adds no launcher icon");
    }

    private static void testApkZipBuilder16KAndV2Signer() throws Exception {
        File tmpDir = Files.createTempDirectory("shimmy_android_test_").toFile();
        try {
            // 1. Create a fake template APK containing an old META-INF signature and an ELF stub.
            File templateApk = new File(tmpDir, "template.apk");
            byte[] fakeManifest = "ANDROID_BINARY_MANIFEST_STUB".getBytes(StandardCharsets.UTF_8);
            byte[] fakeDex = "DEX_STUB_PAYLOAD_0123456789".getBytes(StandardCharsets.UTF_8);
            byte[] fakeSo = new byte[4096];
            for (int i = 0; i < fakeSo.length; ++i) {
                fakeSo[i] = (byte) (i & 0xFF);
            }
            byte[] fakeAsset = new byte[5000];
            for (int i = 0; i < fakeAsset.length; ++i) {
                fakeAsset[i] = (byte) ((i * 7) & 0xFF);
            }

            new ShimmyApkZipBuilder()
                .addDeflatedEntry("AndroidManifest.xml", fakeManifest)
                .addDeflatedEntry("classes.dex", fakeDex)
                .addStoredEntry("lib/arm64-v8a/libgame.so", fakeSo, ShimmyApkZipBuilder.ALIGN_16K)
                .addDeflatedEntry("META-INF/OLD.SF", "OLD_SIG".getBytes(StandardCharsets.UTF_8))
                .addDeflatedEntry("META-INF/OLD.RSA", "OLD_CERT".getBytes(StandardCharsets.UTF_8))
                .writeTo(templateApk);

            // 2. Import template APK, inject uncompressed 16 KiB aligned asset, and write unsigned APK.
            File unsignedApk = new File(tmpDir, "unsigned.apk");
            ShimmyApkZipBuilder builder = new ShimmyApkZipBuilder();
            try (FileInputStream in = new FileInputStream(templateApk)) {
                builder.importTemplateApk(in);
            }
            builder.addStoredEntry("assets/game.pak", fakeAsset, ShimmyApkZipBuilder.ALIGN_16K);
            builder.writeTo(unsignedApk);

            // Verify 16 KiB alignment of BOTH native lib (.so) and uncompressed asset.
            long soOffset = ShimmyApkZipBuilder.findEntryDataOffset(unsignedApk, "lib/arm64-v8a/libgame.so");
            long assetOffset = ShimmyApkZipBuilder.findEntryDataOffset(unsignedApk, "assets/game.pak");
            check(soOffset > 0 && (soOffset % ShimmyApkZipBuilder.ALIGN_16K) == 0,
                  "lib/arm64-v8a/libgame.so is 16 KiB aligned (offset=" + soOffset + ")");
            check(assetOffset > 0 && (assetOffset % ShimmyApkZipBuilder.ALIGN_16K) == 0,
                  "assets/game.pak is 16 KiB aligned (offset=" + assetOffset + ")");
            check(ShimmyApkZipBuilder.verifyEntryAlignment(unsignedApk, "lib/arm64-v8a/libgame.so", 16384),
                  "verifyEntryAlignment confirms 16 KiB native lib alignment");
            check(ShimmyApkZipBuilder.verifyEntryAlignment(unsignedApk, "assets/game.pak", 16384),
                  "verifyEntryAlignment confirms 16 KiB asset alignment");

            // Verify old META-INF signatures were stripped and entries are valid ZIP entries.
            try (ZipFile zf = new ZipFile(unsignedApk)) {
                check(zf.getEntry("META-INF/OLD.SF") == null, "old META-INF/*.SF stripped");
                check(zf.getEntry("META-INF/OLD.RSA") == null, "old META-INF/*.RSA stripped");
                ZipEntry soEntry = zf.getEntry("lib/arm64-v8a/libgame.so");
                check(soEntry != null && soEntry.getMethod() == ZipEntry.STORED, "native lib stored uncompressed");
                ZipEntry dexEntry = zf.getEntry("classes.dex");
                check(dexEntry != null && dexEntry.getMethod() == ZipEntry.DEFLATED, "classes.dex deflated");
            }

            // 3. Test persistent local signing key generation & reload + APK Signature Scheme v2 signing.
            File keyDir = new File(tmpDir, "keys");
            ShimmyLocalSigningKey key1 = ShimmyLocalSigningKey.loadOrCreate(keyDir, "Sample Game");
            ShimmyLocalSigningKey key2 = ShimmyLocalSigningKey.loadOrCreate(keyDir, "Sample Game");
            check(key1.getCertificate().getSerialNumber().equals(key2.getCertificate().getSerialNumber()),
                  "local signing key persists and reloads identically");

            File signedApk = new File(tmpDir, "signed.apk");
            ShimmyApkV2Signer.sign(unsignedApk, signedApk, key2);

            // Verify 16 KiB alignment is preserved AFTER v2 signing!
            check(ShimmyApkZipBuilder.verifyEntryAlignment(signedApk, "lib/arm64-v8a/libgame.so", 16384),
                  "16 KiB alignment preserved after APK v2 signing");
            check(ShimmyApkZipBuilder.verifyEntryAlignment(signedApk, "assets/game.pak", 16384),
                  "16 KiB asset alignment preserved after APK v2 signing");

            // Verify v2 cryptographic signature + 1 MiB chunked SHA-256 digest!
            check(ShimmyApkV2Signer.verifyV2(signedApk), "APK Signature Scheme v2 verification succeeds");

            // Tamper with 1 byte inside signed APK entries and confirm v2 verification FAILS!
            try (RandomAccessFile raf = new RandomAccessFile(signedApk, "rw")) {
                raf.seek(soOffset + 10);
                int b = raf.read();
                raf.seek(soOffset + 10);
                raf.write(b ^ 0xFF);
            }
            check(!ShimmyApkV2Signer.verifyV2(signedApk), "tampered APK fails v2 signature verification");
        } finally {
            deleteRecursive(tmpDir);
        }
    }

    private static byte[] fakePng(int tag, int length) {
        byte[] png = new byte[length];
        byte[] sig = { (byte) 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
        System.arraycopy(sig, 0, png, 0, sig.length);
        for (int i = sig.length; i < length; ++i) {
            png[i] = (byte) (tag + i);
        }
        return png;
    }

    private static byte[] readEntry(ZipFile zf, String name) throws IOException {
        try (InputStream in = zf.getInputStream(zf.getEntry(name))) {
            java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream();
            byte[] buf = new byte[8192];
            int n;
            while ((n = in.read(buf)) >= 0) {
                out.write(buf, 0, n);
            }
            return out.toByteArray();
        }
    }

    /** Lists every local header name in file order, so a duplicate name shows up twice. */
    private static List<String> localEntryNames(File apk) throws IOException {
        List<String> names = new ArrayList<>();
        try (ZipInputStream zis = new ZipInputStream(new FileInputStream(apk))) {
            ZipEntry ze;
            while ((ze = zis.getNextEntry()) != null) {
                names.add(ze.getName());
            }
        }
        return names;
    }

    private static boolean refuses(Runnable action, String messagePart) {
        try {
            action.run();
        } catch (IllegalArgumentException expected) {
            return expected.getMessage() != null && expected.getMessage().contains(messagePart);
        }
        return false;
    }

    private static void testLauncherIconOverride() throws Exception {
        File tmpDir = Files.createTempDirectory("shimmy_icon_test_").toFile();
        try {
            String[] densities = { "mdpi", "hdpi", "xhdpi", "xxhdpi", "xxxhdpi" };
            ShimmyApkZipBuilder tplBuilder = new ShimmyApkZipBuilder()
                .addDeflatedEntry("AndroidManifest.xml", "MANIFEST".getBytes(StandardCharsets.UTF_8))
                .addDeflatedEntry("classes.dex", "DEX".getBytes(StandardCharsets.UTF_8))
                .addStoredEntry("resources.arsc", "ARSC".getBytes(StandardCharsets.UTF_8),
                                ShimmyApkZipBuilder.ALIGN_4)
                .addStoredEntry("lib/arm64-v8a/libgame.so", new byte[2048], ShimmyApkZipBuilder.ALIGN_16K);
            for (int i = 0; i < densities.length; ++i) {
                String v4 = i % 2 == 0 ? "-v4" : "";
                tplBuilder.addStoredEntry("res/mipmap-" + densities[i] + v4 + "/ic_launcher.png",
                                          fakePng(1, 64 + i), ShimmyApkZipBuilder.ALIGN_4);
            }
            tplBuilder
                .addStoredEntry("res/mipmap-xxhdpi-v4/ic_launcher_round.png", fakePng(2, 70),
                                ShimmyApkZipBuilder.ALIGN_4)
                .addDeflatedEntry("res/mipmap-anydpi-v26/ic_launcher.xml",
                                  "ADAPTIVE_XML".getBytes(StandardCharsets.UTF_8))
                .addStoredEntry("res/drawable-xxxhdpi-v4/ic_launcher_foreground.png", fakePng(3, 80),
                                ShimmyApkZipBuilder.ALIGN_4)
                .addStoredEntry("res/mipmap-xxxhdpi/ic_launcher_monochrome.png", fakePng(4, 90),
                                ShimmyApkZipBuilder.ALIGN_4)
                .addStoredEntry("res/mipmap-xxxhdpi/ic_launcher_monochrome_alt.png", fakePng(5, 95),
                                ShimmyApkZipBuilder.ALIGN_4);
            File templateApk = new File(tmpDir, "template.apk");
            tplBuilder.writeTo(templateApk);
            List<String> templateNames = localEntryNames(templateApk);

            Map<String, byte[]> icons = new LinkedHashMap<>();
            for (int i = 0; i < densities.length; ++i) {
                icons.put("mipmap-" + densities[i] + "/ic_launcher.png", fakePng(40 + i, 300 + i * 50));
            }
            icons.put("mipmap-xxhdpi/ic_launcher_round.png", fakePng(50, 333));
            icons.put("drawable-xxxhdpi/ic_launcher_foreground.png", fakePng(60, 4321));
            icons.put("mipmap-xxxhdpi/ic_launcher_monochrome.png", fakePng(70, 1234));

            ShimmyApkZipBuilder builder = new ShimmyApkZipBuilder();
            try (FileInputStream in = new FileInputStream(templateApk)) {
                builder.importTemplateApk(in);
            }
            List<String> replaced = builder.overrideLauncherIcons(icons);
            check(replaced.size() == icons.size(), "every launcher icon key replaced exactly one entry");
            check(replaced.contains("res/mipmap-mdpi-v4/ic_launcher.png")
                      && replaced.contains("res/mipmap-hdpi/ic_launcher.png"),
                  "icon keys match entries with and without an implied version qualifier");
            File unsigned = new File(tmpDir, "icons_unsigned.apk");
            builder.writeTo(unsigned);

            List<String> outNames = localEntryNames(unsigned);
            check(outNames.equals(templateNames), "icon override keeps every entry once and in template order");
            check(new HashSet<>(outNames).size() == outNames.size(), "icon override writes no duplicate entry");

            try (ZipFile zf = new ZipFile(unsigned)) {
                check(zf.size() == templateNames.size(), "central directory holds no duplicate entry");
                for (int i = 0; i < densities.length; ++i) {
                    String v4 = i % 2 == 0 ? "-v4" : "";
                    String name = "res/mipmap-" + densities[i] + v4 + "/ic_launcher.png";
                    check(Arrays.equals(readEntry(zf, name), icons.get("mipmap-" + densities[i] + "/ic_launcher.png")),
                          "density icon replaced: " + name);
                    check(zf.getEntry(name).getMethod() == ZipEntry.STORED, "density icon stays stored: " + name);
                }
                check(Arrays.equals(readEntry(zf, "res/mipmap-xxhdpi-v4/ic_launcher_round.png"),
                                    icons.get("mipmap-xxhdpi/ic_launcher_round.png")), "round icon replaced");
                check(Arrays.equals(readEntry(zf, "res/drawable-xxxhdpi-v4/ic_launcher_foreground.png"),
                                    icons.get("drawable-xxxhdpi/ic_launcher_foreground.png")),
                      "adaptive foreground replaced");
                check(Arrays.equals(readEntry(zf, "res/mipmap-xxxhdpi/ic_launcher_monochrome.png"),
                                    icons.get("mipmap-xxxhdpi/ic_launcher_monochrome.png")),
                      "adaptive monochrome replaced");
                check(Arrays.equals(readEntry(zf, "res/mipmap-xxxhdpi/ic_launcher_monochrome_alt.png"),
                                    fakePng(5, 95)), "icon with a longer name is left alone");
                check(Arrays.equals(readEntry(zf, "res/mipmap-anydpi-v26/ic_launcher.xml"),
                                    "ADAPTIVE_XML".getBytes(StandardCharsets.UTF_8)),
                      "adaptive icon XML is left alone");
            }
            check(ShimmyApkZipBuilder.verifyEntryAlignment(unsigned, "lib/arm64-v8a/libgame.so", 16384),
                  "native lib stays 16 KiB aligned after icon override");

            ShimmyLocalSigningKey key = ShimmyLocalSigningKey.generate("Icon Test");
            File signed = new File(tmpDir, "icons_signed.apk");
            ShimmyApkV2Signer.sign(unsigned, signed, key);
            check(ShimmyApkV2Signer.verifyV2(signed), "APK with overridden icons passes v2 verification");
            check(localEntryNames(signed).equals(templateNames), "signed APK keeps each icon entry once");
            try (ZipFile zf = new ZipFile(signed)) {
                check(Arrays.equals(readEntry(zf, "res/drawable-xxxhdpi-v4/ic_launcher_foreground.png"),
                                    icons.get("drawable-xxxhdpi/ic_launcher_foreground.png")),
                      "signed APK carries the overridden foreground");
            }
            long fgOffset = ShimmyApkZipBuilder.findEntryDataOffset(signed,
                "res/drawable-xxxhdpi-v4/ic_launcher_foreground.png");
            try (RandomAccessFile raf = new RandomAccessFile(signed, "rw")) {
                raf.seek(fgOffset + 100);
                int b = raf.read();
                raf.seek(fgOffset + 100);
                raf.write(b ^ 0x01);
            }
            check(!ShimmyApkV2Signer.verifyV2(signed), "tampering an overridden icon fails v2 verification");

            ShimmyApkZipBuilder fresh = new ShimmyApkZipBuilder();
            try (FileInputStream in = new FileInputStream(templateApk)) {
                fresh.importTemplateApk(in);
            }
            check(refuses(() -> fresh.overrideLauncherIcons(
                      Collections.singletonMap("mipmap-ldpi/ic_launcher.png", fakePng(9, 64))),
                      "res/mipmap-ldpi/ic_launcher.png"),
                  "icon key missing from the template is refused by name");
            check(refuses(() -> fresh.overrideLauncherIcons(
                      Collections.singletonMap("mipmap-xhdpi/ic_launcher.png",
                                               "GIF89a not a png".getBytes(StandardCharsets.UTF_8))),
                      "is not a PNG"),
                  "non-PNG icon bytes are refused");
            for (String bad : new String[] { "../mipmap-xhdpi/ic_launcher.png", "values/ic_launcher.png",
                                             "mipmap-xhdpi-v4/ic_launcher.png", "mipmap-xhdpi/ic_launcher.webp",
                                             "mipmap-xhdpi/sub/ic_launcher.png", "res/mipmap-xhdpi/ic_launcher.png" }) {
                check(refuses(() -> fresh.overrideLauncherIcons(Collections.singletonMap(bad, fakePng(9, 64))),
                              "is malformed"),
                      "malformed icon key is refused: " + bad);
            }
            check(refuses(() -> fresh.overrideLauncherIcons(null), "null"), "null icon map is refused");
            check(fresh.overrideLauncherIcons(Collections.emptyMap()).isEmpty(), "empty icon map changes nothing");
        } finally {
            deleteRecursive(tmpDir);
        }
    }

    private static void deleteRecursive(File f) {
        if (f == null || !f.exists()) return;
        if (f.isDirectory()) {
            File[] kids = f.listFiles();
            if (kids != null) {
                for (File k : kids) deleteRecursive(k);
            }
        }
        f.delete();
    }

    public static void main(String[] args) throws Exception {
        if (args.length == 2 && args[0].equals("--stream-child")) {
            runStreamingScenario(new File(args[1]), 64L * 1024 * 1024 + 321);
            System.out.println("stream child ok (" + passed + " assertions).");
            return;
        }
        testVersionCompare();
        testPrereleaseOrdering();
        testAndroidConfig();
        testWizardState();
        testSupportUrl();
        testPlayerFacingCopy();
        testHeaderIconAsset();
        testApkZipBuilder16KAndV2Signer();
        testLauncherIconOverride();
        testStreamingBuildAndSign();
        testStreamingUnderSmallHeap();
        testCrashReportFormat();
        testCrashStoreHandoff();
        testUninstallPlan();
        testUninstallButtonOffer();
        testUninstallIntentMatchesManifest();
        testConfigFromPropertiesSingleMedia();
        testConfigFromPropertiesMultiMedia();
        testConfigFromAssets();
        testGameConfig();
        testMediaSelection();
        testMultiFileExtractor();
        testArgbPngEncoder();
        testReplaceAllLauncherIcons();
        testGameApkBuild();
        testApkPackTool();
        if (System.getProperty("shimmy.jni.fixture") != null) {
            testNativeExtractorFixture();
            System.out.println("Native extractor fixture ran through android_jni.h.");
        }
        System.out.println("ShimmyAndroidTests passed (" + passed + " assertions).");
    }

    private static File freshDir(String name) throws IOException {
        File dir = Files.createTempDirectory("shimmy-" + name).toFile();
        dir.deleteOnExit();
        return dir;
    }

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
            "format=shimmy-crash-1\npid=7\ntime_unix=0\nsignal=11\nsignal_name=SIGSEGV\nsignal_code=1\n"
            + "fault_address=0x0000000000000000\nprogram_counter=0x0000000000401234\nend=1\n");
        check(nativeRec != null && nativeRec.what().equals("SIGSEGV"), "a native record parses");
        check(nativeRec.formatReport("Example Game", "1.2.0").contains("Signal: SIGSEGV (11), code 1\n"),
              "a native record formats with the fallback title");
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
    }

    private static void testUninstallPlan() throws IOException {
        // A neutral root keeps the library name out of the temp paths the preview prints.
        File root = Files.createTempDirectory("plan-").toFile();
        root.deleteOnExit();
        File files = new File(root, "files");
        File cache = new File(root, "cache");
        File out = new File(files, ShimmyUninstallPlan.OUTPUT_DIR);
        files.mkdirs();
        cache.mkdirs();
        out.mkdirs();
        check(ShimmyUninstallPlan.OUTPUT_DIR.equals("installer_out"), "built APKs stage in installer_out");
        check(ShimmyUninstallPlan.INPUT_PREFIX.equals("installer_input_"), "picked media copies start installer_input_");
        check(ShimmyUninstallPlan.SIGNING_DIR.equals("installer_signing"), "the signing key sits in installer_signing");
        check(ShimmyUninstallPlan.STAGE_DIR.equals("installer_stage"), "staged media sits in installer_stage");
        new File(files, ShimmyUninstallPlan.SIGNING_DIR).mkdirs();
        Files.write(new File(files, "installer_signing/key.p12").toPath(), new byte[] {1});
        new File(cache, "installer_stage/assets").mkdirs();
        Files.write(new File(cache, "installer_input_disc.iso").toPath(), new byte[] {1});
        Files.write(new File(cache, "example-game_unsigned.apk").toPath(), new byte[] {1});
        Files.write(new File(cache, "unrelated.bin").toPath(), new byte[] {1});
        Files.write(new File(out, "example-game.apk").toPath(), new byte[] {1});

        ShimmyUninstallPlan keep = ShimmyUninstallPlan.build(ShimmyUninstallPlan.Choice.KEEP_USER_DATA,
            "example-game", "io.example.game", "example-game.apk", files, cache, out);
        check(keep.getRemove().size() == 4, "keep removes staged media, input, unsigned and built APKs");
        check(keep.getKeep().size() == 1, "keep keeps the signing key");
        check(keep.packageUri().equals("package:io.example.game"), "package uri names the game package");
        check(keep.systemDialogHint().contains("tick Keep app data"), "keep hint asks to tick the box");
        check(keep.describe().contains("Keep    ") && keep.describe().contains("Remove  "), "keep plan text");
        String preview = keep.describe() + ShimmyUninstallPlan.build(ShimmyUninstallPlan.Choice.REMOVE_EVERYTHING,
            "example-game", "io.example.game", "example-game.apk", files, cache, out).describe();
        check(preview.contains("installer_out") && preview.contains("installer_input_disc.iso")
                  && preview.contains("installer_signing") && preview.contains("installer_stage"),
              "the preview lists the installer staging paths");
        check(!preview.toLowerCase(java.util.Locale.ROOT).contains("shimmy"),
              "the uninstall preview shows zero shimmy strings");

        ShimmyUninstallPlan all = ShimmyUninstallPlan.build(ShimmyUninstallPlan.Choice.REMOVE_EVERYTHING,
            "example-game", "io.example.game", "example-game.apk", files, cache, out);
        check(all.getRemove().size() == 5 && all.getKeep().isEmpty(), "everything removes the signing key too");
        check(all.systemDialogHint().contains("leave Keep app data clear"), "everything hint");
        check(all.executeFiles() == 0, "everything removes every installer file");
        check(!new File(files, ShimmyUninstallPlan.SIGNING_DIR).exists(), "signing key is gone");
        check(!new File(cache, "installer_stage").exists(), "staged media is gone");
        check(new File(cache, "unrelated.bin").isFile(), "unrelated cache files stay");

        // The Activity and the APK provider are not built for this JVM, so their sources are read:
        // every staging name comes from the plan and no old name is left anywhere.
        String manifest = System.getProperty("shimmy.installer.manifest");
        check(manifest != null, "the manifest property locates the Android sources");
        File javaDir = new File(new File(manifest).getParentFile().getParentFile(), "java/io/shimmy/installer");
        File[] sources = javaDir.listFiles((d, n) -> n.endsWith(".java"));
        check(sources != null && sources.length > 0, "installer sources are found");
        String[] oldNames = {"shimmy" + "_out", "shimmy" + "_input_", "shimmy" + "_signing", "shimmy" + "_stage"};
        for (File src : sources == null ? new File[0] : sources) {
            String text = new String(Files.readAllBytes(src.toPath()), StandardCharsets.UTF_8);
            for (String old : oldNames) {
                check(!text.contains("\"" + old), src.getName() + " has no " + old + " path");
            }
        }
    }

    // ---- Declarative config, game config, multi media, game APK and host tool ----

    private static InputStream text(String s) {
        return new java.io.ByteArrayInputStream(s.getBytes(StandardCharsets.UTF_8));
    }

    /** Records every call a single file extractor gets. */
    private static final class RecordingExtractor implements ShimmyMediaExtractor {
        final List<String> calls = new ArrayList<>();
        final Map<String, byte[]> icons = new LinkedHashMap<>();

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

        @Override
        public byte[] extractAdaptiveIconPng(File sourceFile) {
            return icons.get(sourceFile.getName());
        }
    }

    private static final String DUTYFREE_PROPS = String.join("\n",
        "# single disc port",
        "gameId=dutyfree2000",
        "title=DutyFree2000",
        "installerPackageId=org.dutyfree2000.installer",
        "gamePackageId=org.dutyfree2000",
        "accentRgb=#2563EB",
        "mediaLabel=TimeSplitters disc image",
        "mediaExtensions=iso,bin, chd",
        "logoAsset=dutyfree2000-logo.png",
        "gameIconAsset=dutyfree2000-game-icon.png",
        "templateApkAsset=game-template.apk",
        "nativeLibrary=dfinstaller",
        "issueUrl=https://example.org/dutyfree2000/issues/new",
        "");

    private static final String MONKEYWARS_PROPS = String.join("\n",
        "gameId=monkeywars",
        "title=MonkeyWars",
        "installerPackageId=org.monkeywars.installer",
        "gamePackageId=org.monkeywars.game",
        "accentRgb=0xC76B12",
        "mediaLabel=N64 ROM",
        "mediaExtensions=.z64, .n64,.v64;.zip",
        "multiMedia=true",
        "logoAsset=monkeywars_title_logo.png",
        "gameIconAsset=monkeywars_glow_icon.png",
        "templateApkAsset=game-template.apk",
        "generatedApkName=MonkeyWars.apk",
        "signingName=MonkeyWars Local Installer",
        "nativeLibrary=mwinstaller",
        "supportUrl=https://example.org/support",
        "");

    private static void testConfigFromPropertiesSingleMedia() throws IOException {
        ShimmyAndroidConfig c = ShimmyAndroidConfig.fromProperties(text(DUTYFREE_PROPS), "1.4.0", null);
        check(c.getGameId().equals("dutyfree2000") && c.getTitle().equals("DutyFree2000"), "props ids");
        check(c.getInstallerPackageId().equals("org.dutyfree2000.installer"), "props installer package");
        check(c.getGamePackageId().equals("org.dutyfree2000"), "props game package");
        check(c.getTargetVersion().equals("1.4.0"), "props target version comes from the caller");
        check(c.getAccentRgb() == 0x2563EB, "props #RRGGBB accent");
        check(c.getMediaLabel().equals("TimeSplitters disc image"), "props media label");
        check(c.getMediaExtensions().equals(Arrays.asList("iso", "bin", "chd")), "props comma extensions");
        check(!c.isMultiMedia(), "multiMedia defaults to false");
        check(c.matchesMediaFilename("Disc.CHD") && !c.matchesMediaFilename("disc.cue"), "props media match");
        check(c.getLogoAsset().equals("dutyfree2000-logo.png"), "props logo");
        check(c.getGameIconAsset().equals("dutyfree2000-game-icon.png"), "props game icon");
        check(c.getTemplateApkAsset().equals("game-template.apk"), "props template");
        check(c.getGeneratedApkName().equals("dutyfree2000.apk"), "generated APK name defaults to gameId.apk");
        check(c.getSigningName().equals("DutyFree2000"), "signing name defaults to the title");
        check(c.getNativeLibrary().equals("dfinstaller"), "props native library");
        check(c.getExtractor() instanceof io.shimmy.installer.ShimmyNativeExtractor
                  && ((io.shimmy.installer.ShimmyNativeExtractor) c.getExtractor()).getNativeLibraryName()
                         .equals("dfinstaller"),
              "a null extractor binds the native library without loading it");
        check(c.getIssueUrl().equals("https://example.org/dutyfree2000/issues/new"), "props issue url");
        check(c.getSupportUrl().equals(ShimmyAndroidConfig.DEFAULT_SUPPORT_URL), "support url default");

        RecordingExtractor given = new RecordingExtractor();
        check(ShimmyAndroidConfig.fromProperties(text(DUTYFREE_PROPS), "1", given).getExtractor() == given,
              "a given extractor wins over nativeLibrary");
    }

    private static void testConfigFromPropertiesMultiMedia() throws IOException {
        ShimmyAndroidConfig c = ShimmyAndroidConfig.fromProperties(text(MONKEYWARS_PROPS), "2.0.0", null);
        check(c.isMultiMedia(), "multiMedia=true");
        check(c.getAccentRgb() == 0xC76B12 && c.getAccentArgb() == 0xFFC76B12, "0x accent");
        check(c.getMediaExtensions().equals(Arrays.asList(".z64", ".n64", ".v64", ".zip")),
              "extensions split on commas and semicolons");
        check(c.getGeneratedApkName().equals("MonkeyWars.apk"), "generated APK name");
        check(c.getSigningName().equals("MonkeyWars Local Installer"), "signing name");
        check(c.getSupportUrl().equals("https://example.org/support"), "support url");
        check(c.getIssueUrl() == null, "no issue url is null");
        check(c.getFileProviderAuthority().equals("org.monkeywars.installer.shimmy.apkprovider"), "authority");

        check(refusesIo(() -> ShimmyAndroidConfig.fromProperties(
                  text(MONKEYWARS_PROPS.replace("accentRgb=0xC76B12", "accentRgb=orange")), "1", null), "accentRgb"),
              "a malformed accent names accentRgb");
        check(refusesIo(() -> ShimmyAndroidConfig.fromProperties(
                  text(MONKEYWARS_PROPS.replace("multiMedia=true", "multiMedia=maybe")), "1", null), "multiMedia"),
              "a malformed boolean names multiMedia");
        check(refusesIo(() -> ShimmyAndroidConfig.fromProperties(
                  text(MONKEYWARS_PROPS.replace("gameId=monkeywars", "")), "1", null), "gameId"),
              "a missing gameId is named");
        check(refusesIo(() -> ShimmyAndroidConfig.fromProperties(
                  text(MONKEYWARS_PROPS.replace("nativeLibrary=mwinstaller", "")), "1", null), "extractor"),
              "no extractor and no nativeLibrary is refused");
        check(refusesIo(() -> ShimmyAndroidConfig.fromProperties(
                  text(MONKEYWARS_PROPS.replace("MonkeyWars.apk", "../x.apk")), "1", null), "generatedApkName"),
              "a generated APK name with a path is refused");
        check(refusesIo(() -> ShimmyAndroidConfig.fromProperties(text(MONKEYWARS_PROPS), " ", null), "targetVersion"),
              "a blank target version is refused");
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
        assets.put(ShimmyAndroidConfig.PROPERTIES_ASSET,
            MONKEYWARS_PROPS.replace("installerPackageId=org.monkeywars.installer\n", ""));
        ShimmyAndroidConfig c = ShimmyAndroidConfig.fromAssets(fakeContext(assets, "org.monkeywars.setup", "3.1.0"));
        check(c.getInstallerPackageId().equals("org.monkeywars.setup"),
              "fromAssets defaults installerPackageId to the running package");
        check(c.getTargetVersion().equals("3.1.0"), "fromAssets targets the installer's versionName");
        check(c.isMultiMedia() && c.getGameId().equals("monkeywars"), "fromAssets reads the asset");

        ShimmyAndroidConfig noVersion = ShimmyAndroidConfig.fromAssets(fakeContext(assets, "org.x", null));
        check(noVersion.getTargetVersion().equals("0"), "a package with no versionName targets 0");

        boolean missing = false;
        try {
            ShimmyAndroidConfig.fromAssets(fakeContext(new LinkedHashMap<>(), "org.x", "1"));
        } catch (IllegalStateException expected) {
            missing = expected.getMessage().contains("Reinstall");
        }
        check(missing, "a missing installer properties asset asks to reinstall");
    }

    private static void testGameConfig() throws IOException {
        ShimmyGameConfig g = ShimmyGameConfig.fromProperties(text(String.join("\n",
            "gameId=dutyfree2000", "title=DutyFree2000", "accentRgb=0x2563EB",
            "issueUrl=https://example.org/issues/new", "captureStderrLog=true",
            "unpackAssetDir=edition/", "unpackMarkerFile=disc.bin", "")));
        check(g.getGameId().equals("dutyfree2000") && g.getTitle().equals("DutyFree2000"), "game ids");
        check(g.getAccentRgb() == 0x2563EB, "game accent");
        check(g.getIssueUrl().equals("https://example.org/issues/new"), "game issue url");
        check(g.isCaptureStderrLog(), "captureStderrLog=true");
        check(g.getUnpackAssetDir().equals("edition"), "unpack dir loses its trailing slash");
        check(g.getUnpackMarkerFile().equals("disc.bin"), "unpack marker");
        check(g.getTargetActivityClass().equals(ShimmyGameConfig.DEFAULT_TARGET_ACTIVITY)
                  && g.getTargetActivityClass().equals("io.shimmy.installer.ShimmyNativeGameActivity"),
              "the target defaults to the native game Activity");

        ShimmyGameConfig sdl = ShimmyGameConfig.fromProperties(text(String.join("\n",
            "gameId=monkeywars", "title=MonkeyWars", "accentRgb=C76B12",
            "targetActivityClass=io.shimmy.installer.ShimmySdlGameActivity", "")));
        check(!sdl.isCaptureStderrLog(), "captureStderrLog defaults to false");
        check(sdl.getUnpackAssetDir() == null && sdl.getUnpackMarkerFile() == null, "no unpack by default");
        check(sdl.getIssueUrl() == null, "no issue url is null");
        check(sdl.getAccentRgb() == 0xC76B12, "bare hex accent");
        check(sdl.getTargetActivityClass().equals("io.shimmy.installer.ShimmySdlGameActivity"), "SDL target");

        String base = "gameId=a\ntitle=A\n";
        check(refusesIo(() -> ShimmyGameConfig.fromProperties(text(base + "unpackAssetDir=../up\n")), "unpackAssetDir"),
              "an unpack dir leaving assets is refused");
        check(refusesIo(() -> ShimmyGameConfig.fromProperties(text(base + "unpackMarkerFile=x\n")), "unpackAssetDir"),
              "a marker needs an unpack dir");
        check(refusesIo(() -> ShimmyGameConfig.fromProperties(
                  text(base + "unpackAssetDir=e\nunpackMarkerFile=a/b\n")), "unpackMarkerFile"),
              "a marker is a plain file name");
        check(refusesIo(() -> ShimmyGameConfig.fromProperties(text(base + "targetActivityClass=Game\n")),
                  "targetActivityClass"),
              "a target must be fully qualified");
        check(refusesIo(() -> ShimmyGameConfig.fromProperties(text("title=A\n")), "gameId"), "game needs gameId");
        check(refusesIo(() -> ShimmyGameConfig.fromProperties(text(base + "captureStderrLog=sure\n")),
                  "captureStderrLog"),
              "a malformed capture flag is named");

        Map<String, String> assets = new LinkedHashMap<>();
        assets.put(ShimmyGameConfig.PROPERTIES_ASSET, base);
        android.content.Context ctx = fakeContext(assets, "io.a", "5.0");
        check(ShimmyGameConfig.fromAssets(ctx).getGameId().equals("a"), "game fromAssets");
        check(ShimmyGameConfig.versionName(ctx).equals("5.0"), "game versionName");
        boolean missing = false;
        try {
            ShimmyGameConfig.fromAssets(fakeContext(new LinkedHashMap<>(), "io.a", "1"));
        } catch (IllegalStateException expected) {
            missing = expected.getMessage().contains("Rebuild");
        }
        check(missing, "a missing game properties asset asks for a rebuild");
    }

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

        check(ex.extractIconPng(files, new File("stage")) == null, "no file icon gives no set icon");
        byte[] png = fakePng(7, 32);
        ex.icons.put("two.z64", png);
        check(ex.extractIconPng(files, new File("stage")) == png, "the set icon is the first file icon found");
    }

    private static void testArgbPngEncoder() throws IOException {
        int[] px = {0xFFC76B12, 0xFF000000, 0x80FFFFFF, 0x00000000, 0xFF00FF00, 0x7F102030};
        byte[] png = ShimmyNativeExtractor.encodeArgbPng(px, 3, 2);
        java.awt.image.BufferedImage img = javax.imageio.ImageIO.read(new java.io.ByteArrayInputStream(png));
        check(img != null && img.getWidth() == 3 && img.getHeight() == 2, "encoded PNG decodes at 3x2");
        boolean same = true;
        for (int y = 0; y < 2; y++) {
            for (int x = 0; x < 3; x++) {
                same &= img.getRGB(x, y) == px[y * 3 + x];
            }
        }
        check(same, "encoded PNG keeps every ARGB pixel");
        check(refuses(() -> ShimmyNativeExtractor.encodeArgbPng(new int[3], 2, 2), "2x2"),
              "too few pixels are refused");
    }

    private static ShimmyApkZipBuilder gameTemplate() {
        return new ShimmyApkZipBuilder()
            .addDeflatedEntry("AndroidManifest.xml", "MANIFEST".getBytes(StandardCharsets.UTF_8))
            .addDeflatedEntry("classes.dex", "DEX".getBytes(StandardCharsets.UTF_8))
            .addStoredEntry("resources.arsc", "ARSC".getBytes(StandardCharsets.UTF_8), ShimmyApkZipBuilder.ALIGN_4)
            .addStoredEntry("lib/arm64-v8a/libgame.so", new byte[3000], ShimmyApkZipBuilder.ALIGN_16K)
            .addStoredEntry("assets/shimmy-game.properties", "gameId=g\ntitle=G\n".getBytes(StandardCharsets.UTF_8),
                            ShimmyApkZipBuilder.ALIGN_16K)
            .addStoredEntry("res/mipmap-mdpi-v4/ic_launcher.png", fakePng(1, 40), ShimmyApkZipBuilder.ALIGN_4)
            .addStoredEntry("res/mipmap-xxxhdpi/ic_launcher_round.png", fakePng(2, 50), ShimmyApkZipBuilder.ALIGN_4)
            .addStoredEntry("res/drawable/icon.png", fakePng(3, 60), ShimmyApkZipBuilder.ALIGN_4)
            .addDeflatedEntry("res/mipmap-anydpi-v26/ic_launcher.xml", "XML".getBytes(StandardCharsets.UTF_8));
    }

    private static void testReplaceAllLauncherIcons() throws Exception {
        check(ShimmyApkZipBuilder.isLauncherIconEntry("res/mipmap-xxhdpi-v4/ic_launcher.png"), "v4 mipmap icon");
        check(ShimmyApkZipBuilder.isLauncherIconEntry("res/mipmap/ic_launcher_round.png"), "bare mipmap round icon");
        check(!ShimmyApkZipBuilder.isLauncherIconEntry("res/drawable/icon.png"), "a drawable is not a launcher icon");
        check(!ShimmyApkZipBuilder.isLauncherIconEntry("res/mipmap-anydpi-v26/ic_launcher.xml"), "xml is kept");
        check(!ShimmyApkZipBuilder.isLauncherIconEntry("assets/res/mipmap-hdpi/ic_launcher.png"), "assets are kept");

        File dir = Files.createTempDirectory("shimmy_allicons_").toFile();
        try {
            File tpl = new File(dir, "template.apk");
            gameTemplate().writeTo(tpl);
            ShimmyApkZipBuilder b = new ShimmyApkZipBuilder();
            try (InputStream in = new FileInputStream(tpl)) {
                b.importTemplateApk(in);
            }
            byte[] icon = ShimmyNativeExtractor.encodeArgbPng(new int[] {0xFFC76B12}, 1, 1);
            List<String> replaced = b.replaceAllLauncherIcons(icon);
            check(replaced.equals(Arrays.asList("res/mipmap-mdpi-v4/ic_launcher.png",
                      "res/mipmap-xxxhdpi/ic_launcher_round.png")),
                  "every mipmap ic_launcher PNG is replaced and nothing else: " + replaced);
            File out = new File(dir, "out.apk");
            b.writeTo(out);
            try (ZipFile zf = new ZipFile(out)) {
                check(Arrays.equals(readEntry(zf, "res/mipmap-mdpi-v4/ic_launcher.png"), icon), "mdpi icon replaced");
                check(Arrays.equals(readEntry(zf, "res/mipmap-xxxhdpi/ic_launcher_round.png"), icon), "round replaced");
                check(Arrays.equals(readEntry(zf, "res/drawable/icon.png"), fakePng(3, 60)), "drawable kept");
            }
            check(localEntryNames(out).size() == new HashSet<>(localEntryNames(out)).size(),
                  "icon replacement adds no duplicate entry");
            check(refuses(() -> b.replaceAllLauncherIcons(new byte[] {1, 2, 3}), "not a PNG"),
                  "a non PNG icon is refused");
        } finally {
            deleteRecursive(dir);
        }
    }

    private static void testGameApkBuild() throws Exception {
        File dir = Files.createTempDirectory("shimmy_gameapk_").toFile();
        try {
            File tpl = new File(dir, "template.apk");
            gameTemplate().writeTo(tpl);
            File stage = new File(dir, "stage");
            new File(stage, "edition").mkdirs();
            byte[] disc = new byte[2100001];
            new java.util.Random(42).nextBytes(disc);
            Files.write(new File(stage, "edition/disc.bin").toPath(), disc);
            Files.write(new File(stage, "edition/version.json").toPath(), "{}".getBytes(StandardCharsets.UTF_8));
            CRC32 crc = new CRC32();
            crc.update(disc);
            byte[] icon = ShimmyNativeExtractor.encodeArgbPng(new int[] {0xFF112233, 0xFF445566, 0, -1}, 2, 2);
            ShimmyLocalSigningKey key = ShimmyLocalSigningKey.generate("Test");
            File unsigned = new File(dir, "unsigned.apk");
            File signed = new File(dir, "out/Game.apk");
            signed.getParentFile().mkdirs();
            List<String> replaced;
            try (InputStream in = new FileInputStream(tpl)) {
                replaced = io.shimmy.installer.ShimmyGameApk.build(in, stage, icon, null, key, unsigned, signed);
            }
            check(replaced.size() == 2, "the extracted icon replaces both template launcher icons");
            check(signed.isFile() && !unsigned.exists() && !new File(dir, "out/Game.apk.tmp").exists(),
                  "the game APK is published and the scratch files are gone");
            check(ShimmyApkV2Signer.verifyV2(signed), "the game APK carries a verifying v2 signature");
            check(ShimmyApkZipBuilder.verifyEntryAlignment(signed, "lib/arm64-v8a/libgame.so", 16384),
                  "the game library stays 16 KiB aligned");
            check(ShimmyApkZipBuilder.verifyEntryAlignment(signed, "assets/edition/disc.bin", 16384),
                  "extracted media is stored 16 KiB aligned");
            try (ZipFile zf = new ZipFile(signed)) {
                check(zf.getEntry("assets/edition/disc.bin").getCrc() == crc.getValue(), "disc bytes survive");
                check(Arrays.equals(readEntry(zf, io.shimmy.installer.ShimmyGameApk.ICON_ASSET), icon),
                      "the icon is stored as assets/shimmy_game_icon.png");
                check(Arrays.equals(readEntry(zf, "res/mipmap-mdpi-v4/ic_launcher.png"), icon), "launcher icon");
                check(zf.getEntry("assets/shimmy-game.properties") != null, "template assets stay");
                check(zf.getEntry("res/drawable/icon.png").getSize() == 60, "non launcher drawables stay");
            }

            Map<String, byte[]> extra = new LinkedHashMap<>();
            extra.put("drawable/icon.png", icon);
            try (InputStream in = new FileInputStream(tpl)) {
                replaced = io.shimmy.installer.ShimmyGameApk.build(in, stage, null, extra, key, unsigned, signed);
            }
            check(replaced.equals(Collections.singletonList("res/drawable/icon.png")),
                  "with no extracted icon only the port's own keys apply");
            try (ZipFile zf = new ZipFile(signed)) {
                check(zf.getEntry(io.shimmy.installer.ShimmyGameApk.ICON_ASSET) == null, "no icon, no icon asset");
                check(Arrays.equals(readEntry(zf, "res/mipmap-mdpi-v4/ic_launcher.png"), fakePng(1, 40)),
                      "no icon keeps the template launcher icon");
            }
        } finally {
            deleteRecursive(dir);
        }
    }

    private static void testApkPackTool() throws Exception {
        File dir = Files.createTempDirectory("shimmy_pack_").toFile();
        try {
            File base = new File(dir, "base.apk");
            new ShimmyApkZipBuilder()
                .addDeflatedEntry("AndroidManifest.xml", "MANIFEST".getBytes(StandardCharsets.UTF_8))
                .addStoredEntry("resources.arsc", "ARSC".getBytes(StandardCharsets.UTF_8), ShimmyApkZipBuilder.ALIGN_4)
                .writeTo(base);
            File dex = new File(dir, "classes.dex");
            Files.write(dex.toPath(), "DEX".getBytes(StandardCharsets.UTF_8));
            File so = new File(dir, "libgame.so");
            Files.write(so.toPath(), new byte[5000]);
            File props = new File(dir, "g.properties");
            Files.write(props.toPath(), "gameId=g\n".getBytes(StandardCharsets.UTF_8));
            File edition = new File(dir, "edition");
            edition.mkdirs();
            Files.write(new File(edition, "disc.bin").toPath(), new byte[777]);
            File unsigned = new File(dir, "unsigned.apk");

            ShimmyApkPack.run(new String[] {"assemble", "--base", base.getPath(), "--out", unsigned.getPath(),
                "--dex", dex.getPath(), "--lib", "arm64-v8a=" + so.getPath(),
                "--asset", "shimmy-game.properties=" + props.getPath(), "--asset-dir", "edition=" + edition.getPath()});
            String[] want = {"--entry", "classes.dex", "--entry", "lib/arm64-v8a/libgame.so",
                "--entry", "assets/shimmy-game.properties", "--entry", "assets/edition/disc.bin"};
            List<String> v = ShimmyApkPack.run(concat(new String[] {"verify", "--apk", unsigned.getPath()}, want));
            check(v.get(0).startsWith("verified ") && v.get(0).contains("6 entries"), "assembled APK verifies: " + v);
            check(packFails(new String[] {"verify", "--apk", unsigned.getPath(), "--signed"}, "v2"),
                  "an unsigned APK fails --signed");
            check(packFails(new String[] {"verify", "--apk", unsigned.getPath(), "--entry", "lib/x86/libgame.so"},
                      "missing lib/x86/libgame.so"),
                  "a missing entry is named");

            File signed = new File(dir, "signed.apk");
            ShimmyApkPack.run(new String[] {"sign", "--in", unsigned.getPath(), "--out", signed.getPath(),
                "--generate-key", "Pack Test"});
            check(ShimmyApkV2Signer.verifyV2(signed), "generated key signing verifies");
            ShimmyApkPack.run(concat(new String[] {"verify", "--apk", signed.getPath(), "--signed"}, want));

            ShimmyLocalSigningKey key = ShimmyLocalSigningKey.generate("Release");
            java.security.KeyStore ks = java.security.KeyStore.getInstance("PKCS12");
            ks.load(null, null);
            char[] pass = "store-pass".toCharArray();
            ks.setKeyEntry("release", key.getPrivateKey(), pass, new java.security.cert.Certificate[] {
                key.getCertificate()});
            File store = new File(dir, "release.p12");
            try (FileOutputStream out = new FileOutputStream(store)) {
                ks.store(out, pass);
            }
            File passFile = new File(dir, "pass.txt");
            Files.write(passFile.toPath(), "store-pass\n".getBytes(StandardCharsets.UTF_8));
            File released = new File(dir, "release.apk");
            List<String> s = ShimmyApkPack.run(new String[] {"sign", "--in", unsigned.getPath(), "--out",
                released.getPath(), "--keystore", store.getPath(), "--storepass-file", passFile.getPath()});
            check(s.get(0).contains("CN=Release"), "keystore signing uses the keystore key: " + s);
            check(ShimmyApkV2Signer.verifyV2(released), "keystore signed APK verifies");

            Files.write(passFile.toPath(), "wrong".getBytes(StandardCharsets.UTF_8));
            check(packFails(new String[] {"sign", "--in", unsigned.getPath(), "--out", released.getPath(),
                      "--keystore", store.getPath(), "--storepass-file", passFile.getPath()}, ""),
                  "a wrong keystore password fails");
            check(packUsage(new String[] {"sign", "--in", unsigned.getPath(), "--out", released.getPath()}),
                  "sign without a key is a usage error");
            check(packUsage(new String[] {"assemble", "--base", base.getPath(), "--out", unsigned.getPath(),
                      "--lib", "arm64-v8a"}),
                  "a lib without abi=path is a usage error");
            check(packUsage(new String[] {"assemble", "--base", base.getPath(), "--out", unsigned.getPath(),
                      "--asset", "../x=" + props.getPath()}),
                  "an asset leaving assets/ is a usage error");
            check(packUsage(new String[] {"frobnicate"}), "an unknown command is a usage error");
        } finally {
            deleteRecursive(dir);
        }
    }

    private static String[] concat(String[] a, String[] b) {
        String[] out = Arrays.copyOf(a, a.length + b.length);
        System.arraycopy(b, 0, out, a.length, b.length);
        return out;
    }

    private static boolean packFails(String[] args, String messagePart) {
        try {
            ShimmyApkPack.run(args);
        } catch (IOException | java.security.GeneralSecurityException e) {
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

            File stage = new File(dir, "stage");
            stage.mkdirs();
            final List<Integer> pcts = new ArrayList<>();
            final List<String> stages = new ArrayList<>();
            ex.extractMediaSet(Arrays.asList(good1, good2), stage, "us,eu", (pct, s) -> {
                pcts.add(pct);
                stages.add(s);
            });
            check(new File(stage, "packs/0.bin").isFile() && new File(stage, "packs/1.bin").isFile(),
                  "native extraction writes every file of the set");
            String roms = new String(Files.readAllBytes(new File(stage, "packs/ROMS").toPath()), StandardCharsets.UTF_8);
            check(roms.equals("edition=us,eu\none.z64\ntwo.z64\n"), "native extraction sees paths and edition: " + roms);
            check(pcts.equals(Arrays.asList(0, 50, 100)) && stages.get(2).equals("Dumps copied"),
                  "C progress reaches the Java listener: " + pcts);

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
                    throw new IllegalStateException("listener gone");
                });
            } catch (IllegalStateException expected) {
                stopped = expected.getMessage().equals("listener gone");
            }
            check(stopped, "a throwing listener stops C extraction and the exception reaches Java");

            ex.extractMedia(good2, stage, "eu", null);
            check(new String(Files.readAllBytes(new File(stage, "packs/ROMS").toPath()), StandardCharsets.UTF_8)
                      .equals("edition=eu\ntwo.z64\n"),
                  "single file extraction runs through the set entry point");

            byte[] png = ex.extractIconPng(Collections.singletonList(good1), stage);
            check(png != null && png.length == 11 && png[0] == (byte) 0x89 && png[8] == 'F',
                  "C PNG bytes come back as is");
            check(Arrays.equals(ex.extractAdaptiveIconPng(good1), png), "single file icon matches");
            byte[] encoded = ex.extractIconPng(Arrays.asList(good1, good2), stage);
            java.awt.image.BufferedImage img = javax.imageio.ImageIO.read(new java.io.ByteArrayInputStream(encoded));
            check(img.getWidth() == 2 && img.getHeight() == 2 && img.getRGB(0, 0) == 0xFFC76B12
                      && img.getRGB(0, 1) == 0x80FFFFFF,
                  "C ARGB pixels are encoded to PNG in Java");
        } finally {
            deleteRecursive(dir);
        }
    }
}
