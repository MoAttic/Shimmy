// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.security.GeneralSecurityException;
import java.security.MessageDigest;
import java.security.Signature;
import java.security.cert.CertificateFactory;
import java.security.cert.X509Certificate;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/**
 * Pure-Java APK Signature Scheme v2 signer and verifier.
 */
public final class ShimmyApkV2Signer {
    public static final int APK_SIG_SCHEME_V2_BLOCK_ID = 0x7109871A;
    public static final int SIG_ALG_RSA_PKCS1_V1_5_SHA256 = 0x0103;
    private static final int CHUNK_SIZE = 1024 * 1024;
    private static final byte[] APK_SIG_BLOCK_MAGIC =
        "APK Sig Block 42".getBytes(StandardCharsets.US_ASCII);

    private ShimmyApkV2Signer() {
    }

    private static final class ZipSections {
        final byte[] entriesSection;
        final byte[] cdSection;
        final byte[] eocdSection;
        final long cdOffset;

        ZipSections(byte[] entriesSection, byte[] cdSection, byte[] eocdSection, long cdOffset) {
            this.entriesSection = entriesSection;
            this.cdSection = cdSection;
            this.eocdSection = eocdSection;
            this.cdOffset = cdOffset;
        }
    }

    public static void sign(File inputApk, File outputApk, ShimmyLocalSigningKey key)
        throws IOException, GeneralSecurityException {
        if (inputApk == null || outputApk == null || key == null) {
            throw new IllegalArgumentException("inputApk, outputApk, and key are required");
        }
        ZipSections zip = readZipSections(inputApk);
        byte[] eocdForDigest = patchEocdCdOffset(zip.eocdSection, (int) zip.entriesSection.length);
        byte[] contentDigest = computeChunkedSha256(zip.entriesSection, zip.cdSection, eocdForDigest);

        byte[] digestItem = lenPrefixed(concat(le32(SIG_ALG_RSA_PKCS1_V1_5_SHA256), lenPrefixed(contentDigest)));
        byte[] digests = lenPrefixed(digestItem);
        byte[] certs = lenPrefixed(lenPrefixed(key.getCertificateDer()));
        byte[] attrs = lenPrefixed(new byte[0]);
        byte[] signedData = concat(digests, certs, attrs);

        Signature rsa = Signature.getInstance("SHA256withRSA");
        rsa.initSign(key.getPrivateKey());
        rsa.update(signedData);
        byte[] sigBytes = rsa.sign();

        byte[] sigItem = lenPrefixed(concat(le32(SIG_ALG_RSA_PKCS1_V1_5_SHA256), lenPrefixed(sigBytes)));
        byte[] signatures = lenPrefixed(sigItem);
        byte[] pubKey = lenPrefixed(key.getPublicKey().getEncoded());

        byte[] signer = lenPrefixed(concat(lenPrefixed(signedData), signatures, pubKey));
        byte[] v2Value = lenPrefixed(signer);
        byte[] signingBlock = buildSigningBlock(v2Value);

        byte[] patchedEocd = patchEocdCdOffset(zip.eocdSection,
            zip.entriesSection.length + signingBlock.length);

        try (FileOutputStream out = new FileOutputStream(outputApk)) {
            out.write(zip.entriesSection);
            out.write(signingBlock);
            out.write(zip.cdSection);
            out.write(patchedEocd);
        }
    }

    /**
     * Verifies the APK Signature Scheme v2 block, RSA-SHA256 signature, and 1 MiB chunked content digest.
     */
    public static boolean verifyV2(File signedApk) throws IOException, GeneralSecurityException {
        byte[] all = readFile(signedApk);
        int eocdOff = findEocdOffset(all);
        if (eocdOff < 0) {
            return false;
        }
        int cdSize = readLe32(all, eocdOff + 12);
        int cdOffset = readLe32(all, eocdOff + 16);
        if (cdOffset < 32 || cdOffset + cdSize > eocdOff) {
            return false;
        }

        // Check APK Signing Block magic immediately before Central Directory.
        int magicOff = cdOffset - 16;
        if (!Arrays.equals(Arrays.copyOfRange(all, magicOff, cdOffset), APK_SIG_BLOCK_MAGIC)) {
            return false;
        }
        long blockSizeFooter = readLe64(all, cdOffset - 24);
        long blockStartLong = cdOffset - 8L - blockSizeFooter;
        if (blockStartLong < 0 || blockStartLong > Integer.MAX_VALUE) {
            return false;
        }
        int blockStart = (int) blockStartLong;
        long blockSizeHeader = readLe64(all, blockStart);
        if (blockSizeHeader != blockSizeFooter) {
            return false;
        }

        // Locate 0x7109871A pair.
        byte[] v2Value = null;
        int pos = blockStart + 8;
        int pairsEnd = cdOffset - 24;
        while (pos + 12 <= pairsEnd) {
            long pairLen = readLe64(all, pos);
            pos += 8;
            if (pairLen < 4 || pos + pairLen > pairsEnd) {
                return false;
            }
            int id = readLe32(all, pos);
            byte[] val = Arrays.copyOfRange(all, pos + 4, (int) (pos + pairLen));
            pos += (int) pairLen;
            if (id == APK_SIG_SCHEME_V2_BLOCK_ID) {
                v2Value = val;
                break;
            }
        }
        if (v2Value == null) {
            return false;
        }

        ByteBuffer buf = ByteBuffer.wrap(v2Value).order(ByteOrder.LITTLE_ENDIAN);
        ByteBuffer signers = getLenPrefixed(buf);
        if (!signers.hasRemaining()) {
            return false;
        }
        ByteBuffer signer = getLenPrefixed(signers);
        byte[] signedDataBytes = getLenPrefixedBytes(signer);
        ByteBuffer signatures = getLenPrefixed(signer);
        byte[] pubKeyBytes = getLenPrefixedBytes(signer);
        if (pubKeyBytes.length == 0) {
            return false;
        }

        ByteBuffer sd = ByteBuffer.wrap(signedDataBytes).order(ByteOrder.LITTLE_ENDIAN);
        ByteBuffer digests = getLenPrefixed(sd);
        ByteBuffer certs = getLenPrefixed(sd);
        if (!digests.hasRemaining() || !certs.hasRemaining()) {
            return false;
        }

        ByteBuffer firstDigest = getLenPrefixed(digests);
        int digestAlg = firstDigest.getInt();
        byte[] expectedDigest = getLenPrefixedBytes(firstDigest);
        if (digestAlg != SIG_ALG_RSA_PKCS1_V1_5_SHA256) {
            return false;
        }

        byte[] certDer = getLenPrefixedBytes(certs);
        CertificateFactory cf = CertificateFactory.getInstance("X.509");
        X509Certificate cert = (X509Certificate) cf.generateCertificate(new ByteArrayInputStream(certDer));

        ByteBuffer firstSig = getLenPrefixed(signatures);
        int sigAlg = firstSig.getInt();
        byte[] sigBytes = getLenPrefixedBytes(firstSig);
        if (sigAlg != SIG_ALG_RSA_PKCS1_V1_5_SHA256) {
            return false;
        }

        Signature verifier = Signature.getInstance("SHA256withRSA");
        verifier.initVerify(cert.getPublicKey());
        verifier.update(signedDataBytes);
        if (!verifier.verify(sigBytes)) {
            return false;
        }

        byte[] section1 = Arrays.copyOfRange(all, 0, blockStart);
        byte[] section3 = Arrays.copyOfRange(all, cdOffset, cdOffset + cdSize);
        byte[] section4 = patchEocdCdOffset(Arrays.copyOfRange(all, eocdOff, all.length), blockStart);
        byte[] actualDigest = computeChunkedSha256(section1, section3, section4);

        return Arrays.equals(expectedDigest, actualDigest);
    }

    private static byte[] buildSigningBlock(byte[] v2Value) {
        long pairLen = 4L + v2Value.length;
        long sizeOfBlock = 8L + pairLen + 8L + 16L;
        ByteArrayOutputStream out = new ByteArrayOutputStream((int) sizeOfBlock + 8);
        writeLe64(out, sizeOfBlock);
        writeLe64(out, pairLen);
        writeLe32(out, APK_SIG_SCHEME_V2_BLOCK_ID);
        out.write(v2Value, 0, v2Value.length);
        writeLe64(out, sizeOfBlock);
        out.write(APK_SIG_BLOCK_MAGIC, 0, APK_SIG_BLOCK_MAGIC.length);
        return out.toByteArray();
    }

    private static byte[] computeChunkedSha256(byte[] s1, byte[] s3, byte[] s4) throws GeneralSecurityException {
        List<byte[]> chunkDigests = new ArrayList<>();
        MessageDigest sha = MessageDigest.getInstance("SHA-256");
        byte[][] sections = new byte[][] { s1, s3, s4 };
        for (byte[] sec : sections) {
            int offset = 0;
            while (offset < sec.length) {
                int len = Math.min(CHUNK_SIZE, sec.length - offset);
                sha.reset();
                sha.update((byte) 0xA5);
                sha.update(le32(len));
                sha.update(sec, offset, len);
                chunkDigests.add(sha.digest());
                offset += len;
            }
        }
        sha.reset();
        sha.update((byte) 0x5A);
        sha.update(le32(chunkDigests.size()));
        for (byte[] d : chunkDigests) {
            sha.update(d);
        }
        return sha.digest();
    }

    private static ZipSections readZipSections(File apk) throws IOException {
        byte[] all = readFile(apk);
        int eocdOff = findEocdOffset(all);
        if (eocdOff < 0) {
            throw new IOException("ZIP End of Central Directory not found");
        }
        int cdSize = readLe32(all, eocdOff + 12);
        int cdOffset = readLe32(all, eocdOff + 16);
        if (cdOffset < 0 || cdSize < 0 || cdOffset + cdSize > eocdOff) {
            throw new IOException("Invalid ZIP Central Directory bounds");
        }
        byte[] entries = Arrays.copyOfRange(all, 0, cdOffset);
        byte[] cd = Arrays.copyOfRange(all, cdOffset, cdOffset + cdSize);
        byte[] eocd = Arrays.copyOfRange(all, eocdOff, all.length);
        return new ZipSections(entries, cd, eocd, cdOffset);
    }

    private static int findEocdOffset(byte[] data) {
        int minPos = Math.max(0, data.length - 22 - 65535);
        for (int pos = data.length - 22; pos >= minPos; --pos) {
            if (readLe32(data, pos) == 0x06054B50) {
                int commentLen = (data[pos + 20] & 0xFF) | ((data[pos + 21] & 0xFF) << 8);
                if (pos + 22 + commentLen == data.length) {
                    return pos;
                }
            }
        }
        return -1;
    }

    private static byte[] patchEocdCdOffset(byte[] eocd, int newCdOffset) {
        byte[] copy = eocd.clone();
        byte[] offBytes = le32(newCdOffset);
        System.arraycopy(offBytes, 0, copy, 16, 4);
        return copy;
    }

    private static ByteBuffer getLenPrefixed(ByteBuffer src) {
        int len = src.getInt();
        byte[] slice = new byte[len];
        src.get(slice);
        return ByteBuffer.wrap(slice).order(ByteOrder.LITTLE_ENDIAN);
    }

    private static byte[] getLenPrefixedBytes(ByteBuffer src) {
        int len = src.getInt();
        byte[] slice = new byte[len];
        src.get(slice);
        return slice;
    }

    private static byte[] lenPrefixed(byte[] body) {
        return concat(le32(body.length), body);
    }

    private static byte[] le32(int v) {
        return new byte[] {
            (byte) (v & 0xFF),
            (byte) ((v >>> 8) & 0xFF),
            (byte) ((v >>> 16) & 0xFF),
            (byte) ((v >>> 24) & 0xFF)
        };
    }

    private static void writeLe32(ByteArrayOutputStream out, int v) {
        out.write(v & 0xFF);
        out.write((v >>> 8) & 0xFF);
        out.write((v >>> 16) & 0xFF);
        out.write((v >>> 24) & 0xFF);
    }

    private static void writeLe64(ByteArrayOutputStream out, long v) {
        for (int i = 0; i < 8; ++i) {
            out.write((int) ((v >>> (i * 8)) & 0xFFL));
        }
    }

    private static int readLe32(byte[] b, int off) {
        return (b[off] & 0xFF)
            | ((b[off + 1] & 0xFF) << 8)
            | ((b[off + 2] & 0xFF) << 16)
            | ((b[off + 3] & 0xFF) << 24);
    }

    private static long readLe64(byte[] b, int off) {
        long v = 0L;
        for (int i = 0; i < 8; ++i) {
            v |= ((long) (b[off + i] & 0xFF)) << (i * 8);
        }
        return v;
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

    private static byte[] readFile(File f) throws IOException {
        try (RandomAccessFile raf = new RandomAccessFile(f, "r")) {
            byte[] buf = new byte[(int) raf.length()];
            raf.readFully(buf);
            return buf;
        }
    }
}
