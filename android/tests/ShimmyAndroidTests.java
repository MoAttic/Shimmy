// SPDX-License-Identifier: MIT
import io.shimmy.installer.ShimmyAndroidConfig;
import io.shimmy.installer.ShimmyApkV2Signer;
import io.shimmy.installer.ShimmyApkZipBuilder;
import io.shimmy.installer.ShimmyCrashReport;
import io.shimmy.installer.ShimmyCrashStore;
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
        check(!namesLibrary(ShimmyAndroidConfig.SUPPORT_CAPTION), "the support caption never names the library");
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
        st.finishBuildSuccess("/tmp/custom.apk");
        check("https://example.org/support-custom".equals(st.getSupportLink()),
              "a successful build shows the support link");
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
        File files = freshDir("files");
        File cache = freshDir("cache");
        File out = freshDir("out");
        new File(files, ShimmyUninstallPlan.SIGNING_DIR).mkdirs();
        Files.write(new File(files, "shimmy_signing/key.p12").toPath(), new byte[] {1});
        new File(cache, "shimmy_stage/assets").mkdirs();
        Files.write(new File(cache, "shimmy_input_disc.iso").toPath(), new byte[] {1});
        Files.write(new File(cache, "example-game_unsigned.apk").toPath(), new byte[] {1});
        Files.write(new File(cache, "unrelated.bin").toPath(), new byte[] {1});
        Files.write(new File(out, "example-game.apk").toPath(), new byte[] {1});

        ShimmyUninstallPlan keep = ShimmyUninstallPlan.build(ShimmyUninstallPlan.Choice.KEEP_USER_DATA,
            "example-game", "io.example.game", files, cache, out);
        check(keep.getRemove().size() == 4, "keep removes staged media, input, unsigned and built APKs");
        check(keep.getKeep().size() == 1, "keep keeps the signing key");
        check(keep.packageUri().equals("package:io.example.game"), "package uri names the game package");
        check(keep.systemDialogHint().contains("tick Keep app data"), "keep hint asks to tick the box");
        check(keep.describe().contains("Keep    ") && keep.describe().contains("Remove  "), "keep plan text");

        ShimmyUninstallPlan all = ShimmyUninstallPlan.build(ShimmyUninstallPlan.Choice.REMOVE_EVERYTHING,
            "example-game", "io.example.game", files, cache, out);
        check(all.getRemove().size() == 5 && all.getKeep().isEmpty(), "everything removes the signing key too");
        check(all.systemDialogHint().contains("leave Keep app data clear"), "everything hint");
        check(all.executeFiles() == 0, "everything removes every installer file");
        check(!new File(files, ShimmyUninstallPlan.SIGNING_DIR).exists(), "signing key is gone");
        check(!new File(cache, "shimmy_stage").exists(), "staged media is gone");
        check(new File(cache, "unrelated.bin").isFile(), "unrelated cache files stay");
    }
}
