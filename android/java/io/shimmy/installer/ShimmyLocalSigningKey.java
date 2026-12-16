// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.math.BigInteger;
import java.nio.charset.StandardCharsets;
import java.security.GeneralSecurityException;
import java.security.KeyFactory;
import java.security.KeyPair;
import java.security.KeyPairGenerator;
import java.security.PrivateKey;
import java.security.PublicKey;
import java.security.SecureRandom;
import java.security.Signature;
import java.security.cert.CertificateFactory;
import java.security.cert.X509Certificate;
import java.security.spec.PKCS8EncodedKeySpec;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;
import java.util.TimeZone;

/**
 * Pure-Java persistent local RSA-2048 signing key and self-signed X.509 v3 certificate generator.
 * Zero external crypto libraries required.
 */
public final class ShimmyLocalSigningKey {
    /** Certificate name when the port gives no title. */
    public static final String FALLBACK_COMMON_NAME = "Local Game Installer";

    private static final byte[] OID_SHA256_WITH_RSA = new byte[] {
        0x06, 0x09, 0x2A, (byte) 0x86, 0x48, (byte) 0x86, (byte) 0xF7, 0x0D, 0x01, 0x01, 0x0B
    };
    private static final byte[] OID_COMMON_NAME = new byte[] {
        0x06, 0x03, 0x55, 0x04, 0x03
    };
    private static final byte[] DER_NULL = new byte[] { 0x05, 0x00 };

    private final PrivateKey privateKey;
    private final PublicKey publicKey;
    private final X509Certificate certificate;
    private final byte[] certificateDer;

    private ShimmyLocalSigningKey(PrivateKey privateKey, PublicKey publicKey,
                                  X509Certificate certificate, byte[] certificateDer) {
        this.privateKey = privateKey;
        this.publicKey = publicKey;
        this.certificate = certificate;
        this.certificateDer = certificateDer;
    }

    public PrivateKey getPrivateKey() {
        return privateKey;
    }

    public PublicKey getPublicKey() {
        return publicKey;
    }

    public X509Certificate getCertificate() {
        return certificate;
    }

    public byte[] getCertificateDer() {
        return certificateDer.clone();
    }

    public static ShimmyLocalSigningKey loadOrCreate(File storageDir, String commonName)
        throws IOException, GeneralSecurityException {
        if (storageDir == null) {
            throw new IllegalArgumentException("storageDir is required");
        }
        if (!storageDir.exists() && !storageDir.mkdirs()) {
            throw new IOException("Failed to create key storage directory: " + storageDir);
        }
        File keyFile = new File(storageDir, "local_signing.pk8");
        File certFile = new File(storageDir, "local_signing.cer");

        if (keyFile.isFile() && certFile.isFile()) {
            byte[] pk8 = readBytes(keyFile);
            byte[] certDer = readBytes(certFile);
            PrivateKey priv = KeyFactory.getInstance("RSA").generatePrivate(new PKCS8EncodedKeySpec(pk8));
            X509Certificate cert = parseCertificate(certDer);
            return new ShimmyLocalSigningKey(priv, cert.getPublicKey(), cert, certDer);
        }

        ShimmyLocalSigningKey created = generate(commonName);
        writeBytes(keyFile, created.privateKey.getEncoded());
        writeBytes(certFile, created.certificateDer);
        return created;
    }

    /** Wraps an existing RSA key and its certificate, such as a release key from a keystore. */
    public static ShimmyLocalSigningKey of(PrivateKey privateKey, X509Certificate certificate)
        throws GeneralSecurityException {
        if (privateKey == null || certificate == null) {
            throw new IllegalArgumentException("privateKey and certificate are required");
        }
        if (!"RSA".equalsIgnoreCase(privateKey.getAlgorithm())) {
            throw new GeneralSecurityException("APK signing here takes an RSA key, not " + privateKey.getAlgorithm());
        }
        return new ShimmyLocalSigningKey(privateKey, certificate.getPublicKey(), certificate,
            certificate.getEncoded());
    }

    public static ShimmyLocalSigningKey generate(String commonName) throws GeneralSecurityException {
        String cn = (commonName == null || commonName.trim().isEmpty())
            ? FALLBACK_COMMON_NAME
            : commonName.trim();

        KeyPairGenerator kpg = KeyPairGenerator.getInstance("RSA");
        kpg.initialize(2048, new SecureRandom());
        KeyPair kp = kpg.generateKeyPair();

        byte[] certDer = buildSelfSignedX509(kp, cn);
        X509Certificate cert = parseCertificate(certDer);
        return new ShimmyLocalSigningKey(kp.getPrivate(), kp.getPublic(), cert, certDer);
    }

    private static X509Certificate parseCertificate(byte[] der) throws GeneralSecurityException {
        CertificateFactory cf = CertificateFactory.getInstance("X.509");
        return (X509Certificate) cf.generateCertificate(new ByteArrayInputStream(der));
    }

    private static byte[] buildSelfSignedX509(KeyPair kp, String commonName) throws GeneralSecurityException {
        byte[] algId = derSeq(concat(OID_SHA256_WITH_RSA, DER_NULL));

        byte[] version = derTag(0xA0, derInteger(BigInteger.valueOf(2))); // v3
        byte[] serialBytes = new byte[16];
        new SecureRandom().nextBytes(serialBytes);
        serialBytes[0] = (byte) ((serialBytes[0] & 0x7F) | 0x01);
        byte[] serial = derInteger(new BigInteger(1, serialBytes));

        byte[] cnAttr = derSeq(concat(OID_COMMON_NAME, derUtf8String(commonName)));
        byte[] rdn = derTag(0x31, cnAttr);
        byte[] name = derSeq(rdn);

        long now = System.currentTimeMillis();
        Date notBefore = new Date(now - 86400_000L);
        Date notAfter = new Date(now + 25L * 365L * 86400_000L);
        byte[] validity = derSeq(concat(derGeneralizedTime(notBefore), derGeneralizedTime(notAfter)));

        byte[] spki = kp.getPublic().getEncoded();

        byte[] tbs = derSeq(concat(version, serial, algId, name, validity, name, spki));

        Signature signer = Signature.getInstance("SHA256withRSA");
        signer.initSign(kp.getPrivate());
        signer.update(tbs);
        byte[] sig = signer.sign();

        return derSeq(concat(tbs, algId, derBitString(sig)));
    }

    private static byte[] derSeq(byte[] content) {
        return derTag(0x30, content);
    }

    private static byte[] derInteger(BigInteger val) {
        return derTag(0x02, val.toByteArray());
    }

    private static byte[] derUtf8String(String s) {
        return derTag(0x0C, s.getBytes(StandardCharsets.UTF_8));
    }

    private static byte[] derGeneralizedTime(Date date) {
        SimpleDateFormat fmt = new SimpleDateFormat("yyyyMMddHHmmss'Z'", Locale.US);
        fmt.setTimeZone(TimeZone.getTimeZone("UTC"));
        return derTag(0x18, fmt.format(date).getBytes(StandardCharsets.US_ASCII));
    }

    private static byte[] derBitString(byte[] bytes) {
        byte[] body = new byte[bytes.length + 1];
        body[0] = 0; // unused bits
        System.arraycopy(bytes, 0, body, 1, bytes.length);
        return derTag(0x03, body);
    }

    private static byte[] derTag(int tag, byte[] content) {
        ByteArrayOutputStream out = new ByteArrayOutputStream(content.length + 6);
        out.write(tag);
        int len = content.length;
        if (len < 0x80) {
            out.write(len);
        } else if (len < 0x100) {
            out.write(0x81);
            out.write(len);
        } else if (len < 0x10000) {
            out.write(0x82);
            out.write((len >>> 8) & 0xFF);
            out.write(len & 0xFF);
        } else {
            out.write(0x83);
            out.write((len >>> 16) & 0xFF);
            out.write((len >>> 8) & 0xFF);
            out.write(len & 0xFF);
        }
        out.write(content, 0, content.length);
        return out.toByteArray();
    }

    private static byte[] concat(byte[]... parts) {
        int total = 0;
        for (byte[] p : parts) {
            total += p.length;
        }
        byte[] out = new byte[total];
        int pos = 0;
        for (byte[] p : parts) {
            System.arraycopy(p, 0, out, pos, p.length);
            pos += p.length;
        }
        return out;
    }

    private static byte[] readBytes(File f) throws IOException {
        try (FileInputStream in = new FileInputStream(f);
             ByteArrayOutputStream out = new ByteArrayOutputStream()) {
            byte[] buf = new byte[4096];
            int n;
            while ((n = in.read(buf)) >= 0) {
                if (n > 0) {
                    out.write(buf, 0, n);
                }
            }
            return out.toByteArray();
        }
    }

    private static void writeBytes(File f, byte[] data) throws IOException {
        try (FileOutputStream out = new FileOutputStream(f)) {
            out.write(data);
        }
    }
}
