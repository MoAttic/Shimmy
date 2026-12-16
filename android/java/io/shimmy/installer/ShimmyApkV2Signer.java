// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.security.GeneralSecurityException;
import java.security.MessageDigest;
import java.security.Signature;
import java.security.cert.CertificateFactory;
import java.security.cert.X509Certificate;
import java.util.Arrays;

/**
 * Pure-Java APK Signature Scheme v2 signer and verifier.
 *
 * <p>Both operations stream the APK in 1 MiB signature-scheme chunks, so heap use stays constant
 * (a couple of reusable 1 MiB buffers plus one 32-byte digest per chunk) regardless of APK size.
 */
public final class ShimmyApkV2Signer {
    public static final int APK_SIG_SCHEME_V2_BLOCK_ID = 0x7109871A;
    public static final int SIG_ALG_RSA_PKCS1_V1_5_SHA256 = 0x0103;
    private static final int CHUNK_SIZE = 1024 * 1024;
    private static final int EOCD_MIN_SIZE = 22;
    private static final int MAX_SIGNING_BLOCK = 16 * 1024 * 1024;
    private static final long ZIP32_MAX = 0xFFFFFFFFL;
    private static final byte[] APK_SIG_BLOCK_MAGIC =
        "APK Sig Block 42".getBytes(StandardCharsets.US_ASCII);

    private ShimmyApkV2Signer() {
    }

    /** Locations of the three ZIP sections inside an unsigned or signed APK file. */
    private static final class Layout {
        final long cdOffset;
        final long cdSize;
        final long eocdOffset;
        final byte[] eocd;

        Layout(long cdOffset, long cdSize, long eocdOffset, byte[] eocd) {
            this.cdOffset = cdOffset;
            this.cdSize = cdSize;
            this.eocdOffset = eocdOffset;
            this.eocd = eocd;
        }
    }

    /** Accumulates per-chunk digests for the v2 top-level content digest. */
    private static final class ChunkDigester {
        private final MessageDigest sha;
        private final ByteArrayOutputStream digests = new ByteArrayOutputStream();
        private int count;

        ChunkDigester() throws GeneralSecurityException {
            sha = MessageDigest.getInstance("SHA-256");
        }

        void addChunk(byte[] buf, int len) {
            sha.reset();
            sha.update((byte) 0xA5);
            sha.update(le32(len));
            sha.update(buf, 0, len);
            byte[] d = sha.digest();
            digests.write(d, 0, d.length);
            count++;
        }

        byte[] finish() {
            sha.reset();
            sha.update((byte) 0x5A);
            sha.update(le32(count));
            sha.update(digests.toByteArray());
            return sha.digest();
        }
    }

    public static void sign(File inputApk, File outputApk, ShimmyLocalSigningKey key)
        throws IOException, GeneralSecurityException {
        if (inputApk == null || outputApk == null || key == null) {
            throw new IllegalArgumentException("inputApk, outputApk, and key are required");
        }
        if (inputApk.getCanonicalFile().equals(outputApk.getCanonicalFile())) {
            throw new IllegalArgumentException("inputApk and outputApk must differ");
        }
        byte[] buf = new byte[CHUNK_SIZE];
        try (RandomAccessFile in = new RandomAccessFile(inputApk, "r")) {
            Layout zip = readLayout(in);
            ChunkDigester digester = new ChunkDigester();

            File parent = outputApk.getAbsoluteFile().getParentFile();
            if (parent != null && !parent.exists() && !parent.mkdirs()) {
                throw new IOException("Failed to create output directory: " + parent);
            }

            try (OutputStream out = new FileOutputStream(outputApk)) {
                // Section 1 is hashed and copied in the same pass.
                streamSection(in, 0L, zip.cdOffset, buf, digester, out);
                // Sections 3 and 4 are hashed now and the central directory is copied after the block.
                streamSection(in, zip.cdOffset, zip.cdSize, buf, digester, null);
                byte[] eocdForDigest = patchEocdCdOffset(zip.eocd, zip.cdOffset);
                digestBytes(eocdForDigest, digester);
                byte[] contentDigest = digester.finish();

                byte[] digestItem = lenPrefixed(concat(le32(SIG_ALG_RSA_PKCS1_V1_5_SHA256),
                                                       lenPrefixed(contentDigest)));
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

                long newCdOffset = zip.cdOffset + signingBlock.length;
                if (newCdOffset > ZIP32_MAX) {
                    throw new IOException("Signed APK exceeds the 4 GiB ZIP limit");
                }
                out.write(signingBlock);
                streamSection(in, zip.cdOffset, zip.cdSize, buf, null, out);
                out.write(patchEocdCdOffset(zip.eocd, newCdOffset));
            }
        }
    }

    /**
     * Verifies the APK Signature Scheme v2 block, RSA-SHA256 signature, and 1 MiB chunked content digest.
     */
    public static boolean verifyV2(File signedApk) throws IOException, GeneralSecurityException {
        try (RandomAccessFile in = new RandomAccessFile(signedApk, "r")) {
            Layout zip = readLayoutOrNull(in);
            if (zip == null) {
                return false;
            }
            long cdOffset = zip.cdOffset;
            if (cdOffset < 32 || cdOffset + zip.cdSize > zip.eocdOffset) {
                return false;
            }

            // The APK Signing Block ends with a size field and magic immediately before the Central Directory.
            byte[] footer = new byte[24];
            in.seek(cdOffset - 24);
            in.readFully(footer);
            if (!Arrays.equals(Arrays.copyOfRange(footer, 8, 24), APK_SIG_BLOCK_MAGIC)) {
                return false;
            }
            long blockSizeFooter = readLe64(footer, 0);
            long blockStart = cdOffset - 8L - blockSizeFooter;
            long blockLen = cdOffset - blockStart;
            if (blockStart < 0 || blockLen < 32 || blockLen > MAX_SIGNING_BLOCK) {
                return false;
            }
            byte[] block = new byte[(int) blockLen];
            in.seek(blockStart);
            in.readFully(block);
            if (readLe64(block, 0) != blockSizeFooter) {
                return false;
            }

            // Locate 0x7109871A pair.
            byte[] v2Value = null;
            int pos = 8;
            int pairsEnd = block.length - 24;
            while (pos + 12 <= pairsEnd) {
                long pairLen = readLe64(block, pos);
                pos += 8;
                if (pairLen < 4 || pos + pairLen > pairsEnd) {
                    return false;
                }
                int id = readLe32(block, pos);
                byte[] val = Arrays.copyOfRange(block, pos + 4, (int) (pos + pairLen));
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

            byte[] chunk = new byte[CHUNK_SIZE];
            ChunkDigester digester = new ChunkDigester();
            streamSection(in, 0L, blockStart, chunk, digester, null);
            streamSection(in, cdOffset, zip.cdSize, chunk, digester, null);
            digestBytes(patchEocdCdOffset(zip.eocd, blockStart), digester);
            return Arrays.equals(expectedDigest, digester.finish());
        }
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

    /**
     * Reads [start, start+length) of the file in chunks of at most 1 MiB. Each chunk is added to the
     * digester when one is given and written to out when one is given.
     */
    private static void streamSection(RandomAccessFile in, long start, long length, byte[] buf,
                                      ChunkDigester digester, OutputStream out) throws IOException {
        in.seek(start);
        long remaining = length;
        while (remaining > 0) {
            int len = (int) Math.min((long) CHUNK_SIZE, remaining);
            in.readFully(buf, 0, len);
            if (digester != null) {
                digester.addChunk(buf, len);
            }
            if (out != null) {
                out.write(buf, 0, len);
            }
            remaining -= len;
        }
    }

    private static void digestBytes(byte[] data, ChunkDigester digester) {
        int offset = 0;
        while (offset < data.length) {
            int len = Math.min(CHUNK_SIZE, data.length - offset);
            digester.addChunk(Arrays.copyOfRange(data, offset, offset + len), len);
            offset += len;
        }
    }

    private static Layout readLayout(RandomAccessFile in) throws IOException {
        Layout layout = readLayoutOrNull(in);
        if (layout == null) {
            throw new IOException("ZIP End of Central Directory not found or central directory bounds invalid");
        }
        return layout;
    }

    private static Layout readLayoutOrNull(RandomAccessFile in) throws IOException {
        long fileLen = in.length();
        int tailLen = (int) Math.min(fileLen, (long) EOCD_MIN_SIZE + 65535);
        if (tailLen < EOCD_MIN_SIZE) {
            return null;
        }
        byte[] tail = new byte[tailLen];
        in.seek(fileLen - tailLen);
        in.readFully(tail);
        int eocdPos = findEocdOffset(tail);
        if (eocdPos < 0) {
            return null;
        }
        long eocdOffset = fileLen - tailLen + eocdPos;
        long cdSize = readLe32(tail, eocdPos + 12) & ZIP32_MAX;
        long cdOffset = readLe32(tail, eocdPos + 16) & ZIP32_MAX;
        if (cdOffset + cdSize > eocdOffset) {
            return null;
        }
        return new Layout(cdOffset, cdSize, eocdOffset, Arrays.copyOfRange(tail, eocdPos, tailLen));
    }

    private static int findEocdOffset(byte[] data) {
        for (int pos = data.length - EOCD_MIN_SIZE; pos >= 0; --pos) {
            if (readLe32(data, pos) == 0x06054B50) {
                int commentLen = (data[pos + 20] & 0xFF) | ((data[pos + 21] & 0xFF) << 8);
                if (pos + EOCD_MIN_SIZE + commentLen == data.length) {
                    return pos;
                }
            }
        }
        return -1;
    }

    private static byte[] patchEocdCdOffset(byte[] eocd, long newCdOffset) {
        byte[] copy = eocd.clone();
        byte[] offBytes = le32((int) newCdOffset);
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
}
