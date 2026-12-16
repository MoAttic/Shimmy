// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.security.GeneralSecurityException;
import java.security.Key;
import java.security.KeyStore;
import java.security.PrivateKey;
import java.security.cert.Certificate;
import java.security.cert.X509Certificate;
import java.util.ArrayList;
import java.util.Enumeration;
import java.util.List;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * Host command line APK assembler, signer and verifier, run by cmake/ShimmyAndroidApk.cmake.
 *
 * <pre>
 * ShimmyApkPack assemble --base aapt2.apk --out unsigned.apk [--dex classes.dex]...
 *                        [--lib abi=libgame.so]... [--asset name=file]... [--asset-dir prefix=dir]...
 * ShimmyApkPack sign --in unsigned.apk --out signed.apk
 *                    (--keystore file (--storepass-env VAR | --storepass-file file) [--alias name]
 *                     [--keypass-env VAR | --keypass-file file] | --generate-key "Common Name")
 * ShimmyApkPack verify --apk file.apk [--signed] [--entry name]...
 * </pre>
 *
 * <p>assemble keeps every native library and asset stored and 16 KiB aligned. verify checks that
 * alignment, the named entries and, with --signed, the APK Signature Scheme v2 block.
 */
public final class ShimmyApkPack {
    private ShimmyApkPack() {
    }

    public static void main(String[] args) {
        try {
            run(args);
        } catch (UsageException e) {
            System.err.println("shimmy_apk_pack: " + e.getMessage());
            System.exit(2);
        } catch (IOException | GeneralSecurityException | RuntimeException e) {
            System.err.println("shimmy_apk_pack: " + e.getMessage());
            System.exit(1);
        }
    }

    /** A malformed command line. */
    public static final class UsageException extends Exception {
        UsageException(String message) {
            super(message);
        }
    }

    /** Runs one command. Returns the lines it printed, for tests. */
    public static List<String> run(String[] args) throws UsageException, IOException, GeneralSecurityException {
        if (args.length == 0) {
            throw new UsageException("name a command: assemble, sign or verify");
        }
        Options o = new Options(args);
        List<String> out = new ArrayList<>();
        switch (args[0]) {
            case "assemble":
                out.add(assemble(o));
                break;
            case "sign":
                out.add(sign(o));
                break;
            case "verify":
                out.add(verify(o));
                break;
            default:
                throw new UsageException("unknown command " + args[0] + ". Use assemble, sign or verify.");
        }
        for (String line : out) {
            System.out.println(line);
        }
        return out;
    }

    private static final class Options {
        final List<String[]> pairs = new ArrayList<>();

        Options(String[] args) throws UsageException {
            for (int i = 1; i < args.length; i++) {
                String flag = args[i];
                if (!flag.startsWith("--")) {
                    throw new UsageException("expected a --flag, got " + flag);
                }
                if (flag.equals("--signed")) {
                    pairs.add(new String[] {flag, "true"});
                    continue;
                }
                if (i + 1 >= args.length) {
                    throw new UsageException(flag + " needs a value");
                }
                pairs.add(new String[] {flag, args[++i]});
            }
        }

        List<String> all(String flag) {
            List<String> v = new ArrayList<>();
            for (String[] p : pairs) {
                if (p[0].equals(flag)) {
                    v.add(p[1]);
                }
            }
            return v;
        }

        String one(String flag) throws UsageException {
            List<String> v = all(flag);
            if (v.size() > 1) {
                throw new UsageException(flag + " is given more than once");
            }
            return v.isEmpty() ? null : v.get(0);
        }

        String required(String flag) throws UsageException {
            String v = one(flag);
            if (v == null || v.isEmpty()) {
                throw new UsageException(flag + " is required");
            }
            return v;
        }

        boolean has(String flag) {
            return !all(flag).isEmpty();
        }
    }

    private static String[] split(String flag, String value) throws UsageException {
        int eq = value.indexOf('=');
        if (eq <= 0 || eq == value.length() - 1) {
            throw new UsageException(flag + " takes name=path, not " + value);
        }
        return new String[] {value.substring(0, eq), value.substring(eq + 1)};
    }

    private static File existingFile(String path) throws IOException {
        File f = new File(path);
        if (!f.isFile()) {
            throw new IOException("no such file: " + path);
        }
        return f;
    }

    static String assemble(Options o) throws UsageException, IOException {
        File base = existingFile(o.required("--base"));
        File out = new File(o.required("--out"));
        ShimmyApkZipBuilder apk = new ShimmyApkZipBuilder();
        try (InputStream in = new FileInputStream(base)) {
            apk.importTemplateApk(in);
        }
        for (String dex : o.all("--dex")) {
            File f = existingFile(dex);
            if (!f.getName().matches("classes[0-9]*\\.dex")) {
                throw new UsageException("--dex takes classes.dex, classes2.dex and so on, not " + f.getName());
            }
            apk.addFile(f.getName(), f, false);
        }
        for (String lib : o.all("--lib")) {
            String[] kv = split("--lib", lib);
            File f = existingFile(kv[1]);
            if (!kv[0].matches("[a-z0-9_-]+") || !f.getName().matches("lib[A-Za-z0-9_.+-]+\\.so")) {
                throw new UsageException("--lib takes abi=path/libname.so, not " + lib);
            }
            apk.addFile("lib/" + kv[0] + "/" + f.getName(), f, true);
        }
        for (String asset : o.all("--asset")) {
            String[] kv = split("--asset", asset);
            checkRelative("--asset", kv[0]);
            apk.addFile("assets/" + kv[0], existingFile(kv[1]), true);
        }
        for (String dir : o.all("--asset-dir")) {
            String[] kv = split("--asset-dir", dir);
            checkRelative("--asset-dir", kv[0]);
            File d = new File(kv[1]);
            if (!d.isDirectory()) {
                throw new IOException("no such folder: " + kv[1]);
            }
            apk.addDirectory("assets/" + kv[0], d, true);
        }
        apk.writeTo(out);
        return "assembled " + out + " (" + apk.entryNames().size() + " entries)";
    }

    private static void checkRelative(String flag, String name) throws UsageException {
        if (name.startsWith("/") || name.contains("..") || name.contains("\\") || name.isEmpty()) {
            throw new UsageException(flag + " names a relative asset path, not " + name);
        }
    }

    static String sign(Options o) throws UsageException, IOException, GeneralSecurityException {
        File in = existingFile(o.required("--in"));
        File out = new File(o.required("--out"));
        ShimmyLocalSigningKey key;
        if (o.has("--generate-key")) {
            if (o.has("--keystore")) {
                throw new UsageException("use --keystore or --generate-key, not both");
            }
            key = ShimmyLocalSigningKey.generate(o.required("--generate-key"));
        } else {
            key = loadKeyStore(o);
        }
        ShimmyApkV2Signer.sign(in, out, key);
        if (!ShimmyApkV2Signer.verifyV2(out)) {
            throw new IOException("signed APK failed its v2 check: " + out);
        }
        return "signed " + out + " as " + key.getCertificate().getSubjectX500Principal().getName();
    }

    private static char[] secret(String envName, String flag) throws UsageException {
        String v = System.getenv(envName);
        if (v == null) {
            throw new UsageException(flag + " names " + envName + ", which is not set");
        }
        return v.toCharArray();
    }

    private static char[] secretFile(String path) throws IOException {
        byte[] raw = java.nio.file.Files.readAllBytes(existingFile(path).toPath());
        String text = new String(raw, java.nio.charset.StandardCharsets.UTF_8);
        int end = text.indexOf('\n');
        if (end >= 0) {
            text = text.substring(0, end);
        }
        if (text.endsWith("\r")) {
            text = text.substring(0, text.length() - 1);
        }
        return text.toCharArray();
    }

    private static char[] password(Options o, String envFlag, String fileFlag)
        throws UsageException, IOException {
        String env = o.one(envFlag);
        String file = o.one(fileFlag);
        if (env != null && file != null) {
            throw new UsageException("use " + envFlag + " or " + fileFlag + ", not both");
        }
        if (env != null) {
            return secret(env, envFlag);
        }
        return file == null ? null : secretFile(file);
    }

    private static ShimmyLocalSigningKey loadKeyStore(Options o)
        throws UsageException, IOException, GeneralSecurityException {
        File store = existingFile(o.required("--keystore"));
        char[] storePass = password(o, "--storepass-env", "--storepass-file");
        if (storePass == null) {
            throw new UsageException("--keystore needs --storepass-env or --storepass-file");
        }
        char[] keyPass = password(o, "--keypass-env", "--keypass-file");
        if (keyPass == null) {
            keyPass = storePass;
        }
        KeyStore ks = KeyStore.getInstance(store, storePass);
        String alias = o.one("--alias");
        if (alias == null) {
            Enumeration<String> aliases = ks.aliases();
            while (aliases.hasMoreElements()) {
                String a = aliases.nextElement();
                if (ks.isKeyEntry(a)) {
                    alias = a;
                    break;
                }
            }
            if (alias == null) {
                throw new GeneralSecurityException("keystore holds no private key: " + store);
            }
        }
        Key k = ks.getKey(alias, keyPass);
        Certificate cert = ks.getCertificate(alias);
        if (!(k instanceof PrivateKey) || !(cert instanceof X509Certificate)) {
            throw new GeneralSecurityException("keystore alias " + alias + " is not a private key with an X.509"
                + " certificate");
        }
        return ShimmyLocalSigningKey.of((PrivateKey) k, (X509Certificate) cert);
    }

    static String verify(Options o) throws UsageException, IOException, GeneralSecurityException {
        File apk = existingFile(o.required("--apk"));
        List<String> problems = new ArrayList<>();
        int count = 0;
        try (ZipFile zip = new ZipFile(apk)) {
            if (zip.getEntry("AndroidManifest.xml") == null) {
                problems.add("missing AndroidManifest.xml");
            }
            for (String name : o.all("--entry")) {
                if (zip.getEntry(name) == null) {
                    problems.add("missing " + name);
                }
            }
            Enumeration<? extends ZipEntry> entries = zip.entries();
            while (entries.hasMoreElements()) {
                ZipEntry e = entries.nextElement();
                count++;
                String name = e.getName();
                boolean lib = name.toLowerCase(Locale.ROOT).startsWith("lib/") && name.endsWith(".so");
                if (lib && e.getMethod() != ZipEntry.STORED) {
                    problems.add(name + " is compressed; native libraries must be stored");
                }
                if (e.getMethod() == ZipEntry.STORED) {
                    int align = ShimmyApkZipBuilder.requires16KAlignment(name, true)
                        ? ShimmyApkZipBuilder.ALIGN_16K : ShimmyApkZipBuilder.ALIGN_4;
                    if (!ShimmyApkZipBuilder.verifyEntryAlignment(apk, name, align)) {
                        problems.add(name + " is not " + align + " byte aligned");
                    }
                }
            }
        }
        boolean signed = o.has("--signed");
        if (signed && !ShimmyApkV2Signer.verifyV2(apk)) {
            problems.add("APK Signature Scheme v2 block is missing or does not verify");
        }
        if (!problems.isEmpty()) {
            throw new IOException(apk + ": " + String.join("; ", problems));
        }
        return "verified " + apk + " (" + count + " entries" + (signed ? ", v2 signature" : "") + ")";
    }
}
