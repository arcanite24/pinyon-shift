package studio.deimos.pinyonshift;

import java.io.EOFException;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.ByteBuffer;
import java.nio.channels.FileChannel;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.Comparator;
import java.util.Deque;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/**
 * Pure-Java retail archive importer for Android standalone setup.
 *
 * Supports:
 *  - Xbox 360 XDVDFS disc images (.iso: XISO, XGD3, XGD2, XGD1) read directly
 *    from a seekable FileChannel without creating a temporary 8.7 GB copy.
 *  - Xbox 360 STFS Title Update 4 containers (tu00000001_00000000).
 *  - Title Update 4 .zip archives containing either tu00000001_00000000
 *    (at root or inside a subfolder such as 4D5309C9/000B0000/) or the four
 *    extracted TU4 payload files directly.
 *
 * Verifies the retail USA (MS-2505) executables and all four TU4 payload files
 * against the pinned SHA-256 hashes from config/supported-dumps.json and
 * config/supported-title-updates.json.
 */
final class GameArchiveImporter {
    static final String TU4_PACKAGE_NAME = "tu00000001_00000000";
    static final long TU4_PACKAGE_SIZE = 15728640L;
    static final String TU4_PACKAGE_SHA256 =
            "CC49029A819EB83C75DA1D188D15CEBDF1CEBE9899B9B5B449D6DF982DCE9112";

    static final String[] TU4_REQUIRED_FILES = {
            "default.xexp",
            "SpeechFacade_default.xexp",
            "XMediaFacade_default.xexp",
            "media.zip"
    };

    private static final byte[] XDVDFS_MAGIC =
            "MICROSOFT*XBOX*MEDIA".getBytes(StandardCharsets.US_ASCII);
    private static final long[] XDVDFS_PARTITION_OFFSETS = {
            0L, 0x2080000L, 0xFD90000L, 0x18300000L
    };
    private static final int XDVDFS_SECTOR_SIZE = 2048;
    private static final long MAX_DIR_TABLE_BYTES = 64L << 20;

    private static final int STFS_BLOCK_SIZE = 0x1000;
    private static final int STFS_L0_BLOCKS = 170;
    private static final int STFS_L1_BLOCKS = 170 * 170;
    private static final int STFS_END_OF_CHAIN = 0xFFFFFF;
    private static final int STFS_MAGIC_CON = 0x434F4E20;
    private static final int STFS_MAGIC_PIRS = 0x50495253;
    private static final int STFS_MAGIC_LIVE = 0x4C495645;

    private static final Map<String, ExpectedFile> BASE_EXECUTABLES;
    private static final Map<String, ExpectedFile> TU4_FILES;

    static {
        Map<String, ExpectedFile> base = new LinkedHashMap<>();
        putExpected(base, "default.xex", 20856832L,
                "DB40DF605ADE49A612B35A7A24C38F6004BCB17A88ED6B48288DE16DF9E3987C");
        putExpected(base, "SpeechFacade_default.xex", 2138112L,
                "D54F6AAE6AE2FD6DA9B8C37D48F0A6BB295CAA18AD82D0D9DF66026141A41594");
        putExpected(base, "XMediaFacade_default.xex", 2662400L,
                "ED285BEEFEAFCDC90CF64D6085D19C874E3F1E15072C12CDF9BA2237C88E2CE5");
        BASE_EXECUTABLES = Collections.unmodifiableMap(base);

        Map<String, ExpectedFile> tu4 = new LinkedHashMap<>();
        putExpected(tu4, "default.xexp", 2850816L,
                "C086C2AD79F475A9180BF086F398248E2FC8CEBC71A2653919AEE05E9825686B");
        putExpected(tu4, "SpeechFacade_default.xexp", 876544L,
                "05B829730DC73A06BA25A1A222F4901A396B909ACD4E1E6DDA33F90F69264C0C");
        putExpected(tu4, "XMediaFacade_default.xexp", 876544L,
                "0FF34006B5BC842066D061D7CE196DC1CAF3A27BC83983306AF9BD1F96F9BAB5");
        putExpected(tu4, "media.zip", 10975642L,
                "DFB31D11BF00153CFC5F3634681A41EA7E2A877D470230A148721BA3CCD5BAB3");
        TU4_FILES = Collections.unmodifiableMap(tu4);
    }

    private static void putExpected(Map<String, ExpectedFile> map, String name, long size, String sha256) {
        map.put(name.toLowerCase(Locale.ROOT), new ExpectedFile(name, size, sha256));
    }

    interface ProgressListener {
        void onStatus(String message);
        void onProgress(long doneBytes, long totalBytes, int fileNumber, int fileCount);
    }

    private static final class ExpectedFile {
        final String canonicalName;
        final long size;
        final String sha256;

        ExpectedFile(String canonicalName, long size, String sha256) {
            this.canonicalName = canonicalName;
            this.size = size;
            this.sha256 = sha256;
        }
    }

    private static final class IsoEntry {
        final String guestPath;
        final long sector;
        final long size;

        IsoEntry(String guestPath, long sector, long size) {
            this.guestPath = guestPath;
            this.sector = sector;
            this.size = size;
        }
    }

    private static final class DirTask {
        final String prefix;
        final long sector;
        final long size;

        DirTask(String prefix, long sector, long size) {
            this.prefix = prefix;
            this.sector = sector;
            this.size = size;
        }
    }

    private GameArchiveImporter() {}

    // ---- Format detection -----------------------------------------------

    static boolean isXdvdfsIso(FileChannel channel) {
        try {
            return findXdvdfsHeader(channel) != null;
        } catch (IOException error) {
            return false;
        }
    }

    static boolean isStfsMagic(byte[] header4) {
        if (header4 == null || header4.length < 4) return false;
        int magic = u32BE(header4, 0);
        return magic == STFS_MAGIC_LIVE || magic == STFS_MAGIC_PIRS || magic == STFS_MAGIC_CON;
    }

    static boolean isZipMagic(byte[] header4) {
        if (header4 == null || header4.length < 4) return false;
        return header4[0] == 0x50 && header4[1] == 0x4B
                && (header4[2] == 0x03 || header4[2] == 0x05 || header4[2] == 0x07)
                && (header4[3] == 0x04 || header4[3] == 0x06 || header4[3] == 0x08);
    }

    static boolean zipLooksLikeTitleUpdate(InputStream in) {
        try (ZipInputStream zis = new ZipInputStream(in)) {
            boolean hasXexp = false;
            boolean hasMedia = false;
            ZipEntry entry;
            while ((entry = zis.getNextEntry()) != null) {
                if (entry.isDirectory()) continue;
                String base = baseName(entry.getName());
                if (base == null) continue;
                if (base.equalsIgnoreCase(TU4_PACKAGE_NAME)) {
                    return true;
                }
                if (base.equalsIgnoreCase("default.xexp")) hasXexp = true;
                if (base.equalsIgnoreCase("media.zip")) hasMedia = true;
                if (hasXexp && hasMedia) return true;
            }
            return false;
        } catch (IOException error) {
            return false;
        }
    }

    // ---- Xbox 360 ISO (XDVDFS) extraction -------------------------------

    private static final class XdvdfsHeader {
        final long partitionOffset;
        final long rootSector;
        final long rootSize;

        XdvdfsHeader(long partitionOffset, long rootSector, long rootSize) {
            this.partitionOffset = partitionOffset;
            this.rootSector = rootSector;
            this.rootSize = rootSize;
        }
    }

    private static XdvdfsHeader findXdvdfsHeader(FileChannel channel) throws IOException {
        long fileSize = channel.size();
        byte[] header = new byte[28];
        for (long offset : XDVDFS_PARTITION_OFFSETS) {
            long pos = offset + 32L * XDVDFS_SECTOR_SIZE;
            if (pos + header.length > fileSize) continue;
            readFully(channel, pos, header, 0, header.length);
            if (startsWith(header, XDVDFS_MAGIC)) {
                long rootSector = u32LE(header, 20);
                long rootSize = u32LE(header, 24);
                return new XdvdfsHeader(offset, rootSector, rootSize);
            }
        }
        return null;
    }

    static int extractIso(FileChannel channel, File gameBaseDir, File incompleteMarker,
                          ProgressListener listener) throws IOException {
        if (listener != null) listener.onStatus("Reading Xbox 360 disc image…");
        XdvdfsHeader header = findXdvdfsHeader(channel);
        if (header == null) {
            throw new IOException("not an Xbox 360 disc image (XDVDFS header not found)");
        }

        List<IsoEntry> entries = listXdvdfsFiles(channel, header);
        Map<String, IsoEntry> byLower = new HashMap<>();
        for (IsoEntry entry : entries) {
            byLower.put(entry.guestPath.toLowerCase(Locale.ROOT), entry);
        }
        for (ExpectedFile exe : BASE_EXECUTABLES.values()) {
            IsoEntry found = byLower.get(exe.canonicalName.toLowerCase(Locale.ROOT));
            if (found == null) {
                throw new IOException("unsupported disc image: missing " + exe.canonicalName);
            }
            if (found.size != exe.size) {
                throw new IOException("unsupported disc image: " + exe.canonicalName
                        + " size mismatch (need Forza Horizon USA, MS-2505)");
            }
        }

        // Extract and SHA-256 verify the 3 executables first so an unsupported
        // ISO fails in seconds, then extract remaining files in sector order.
        Collections.sort(entries, new Comparator<IsoEntry>() {
            @Override
            public int compare(IsoEntry a, IsoEntry b) {
                boolean aExe = BASE_EXECUTABLES.containsKey(a.guestPath.toLowerCase(Locale.ROOT));
                boolean bExe = BASE_EXECUTABLES.containsKey(b.guestPath.toLowerCase(Locale.ROOT));
                if (aExe != bExe) return aExe ? -1 : 1;
                return Long.compare(a.sector, b.sector);
            }
        });

        long totalBytes = 0;
        long neededBytes = 0;
        for (IsoEntry entry : entries) {
            totalBytes += entry.size;
            File target = safeChild(gameBaseDir, entry.guestPath);
            boolean mustVerify = BASE_EXECUTABLES.containsKey(entry.guestPath.toLowerCase(Locale.ROOT));
            if (mustVerify || !target.isFile() || target.length() != entry.size) {
                neededBytes += entry.size;
            }
        }

        gameBaseDir.mkdirs();
        long usable = gameBaseDir.getUsableSpace();
        if (usable > 0 && neededBytes > usable - (256L << 20)) {
            throw new IOException("not enough free space to extract ISO ("
                    + formatSize(neededBytes) + " needed)");
        }

        incompleteMarker.getParentFile().mkdirs();
        new FileOutputStream(incompleteMarker).close();

        byte[] buffer = new byte[1 << 20];
        ByteBuffer bb = ByteBuffer.wrap(buffer);
        long done = 0;
        int count = entries.size();
        for (int i = 0; i < count; i++) {
            IsoEntry entry = entries.get(i);
            ExpectedFile exeSpec = BASE_EXECUTABLES.get(entry.guestPath.toLowerCase(Locale.ROOT));
            File target = safeChild(gameBaseDir, entry.guestPath);

            if (exeSpec == null && target.isFile() && target.length() == entry.size) {
                done += entry.size;
                if (listener != null) listener.onProgress(done, totalBytes, i + 1, count);
                continue;
            }

            if (exeSpec != null && target.isFile() && target.length() == entry.size) {
                if (exeSpec.sha256.equalsIgnoreCase(sha256File(target))) {
                    done += entry.size;
                    if (listener != null) listener.onProgress(done, totalBytes, i + 1, count);
                    continue;
                }
            }

            target.getParentFile().mkdirs();
            File part = new File(target.getPath() + ".part");
            MessageDigest md = exeSpec != null ? newSha256() : null;
            long position = header.partitionOffset + entry.sector * XDVDFS_SECTOR_SIZE;
            long remaining = entry.size;
            long fileBefore = done;

            try (OutputStream out = new FileOutputStream(part)) {
                while (remaining > 0) {
                    int toRead = (int) Math.min(remaining, buffer.length);
                    bb.clear();
                    bb.limit(toRead);
                    int read = channel.read(bb, position);
                    if (read <= 0) {
                        throw new EOFException("disc image ended unexpectedly while reading "
                                + entry.guestPath);
                    }
                    out.write(buffer, 0, read);
                    if (md != null) md.update(buffer, 0, read);
                    position += read;
                    remaining -= read;
                    done += read;
                    if (listener != null) listener.onProgress(done, totalBytes, i + 1, count);
                }
            } catch (IOException error) {
                part.delete();
                throw error;
            }

            if (part.length() != entry.size) {
                part.delete();
                throw new IOException("incomplete extraction of " + entry.guestPath);
            }
            if (exeSpec != null) {
                String actualHash = toHex(md.digest());
                if (!exeSpec.sha256.equalsIgnoreCase(actualHash)) {
                    part.delete();
                    throw new IOException("unsupported disc image: " + exeSpec.canonicalName
                            + " SHA-256 mismatch (need Forza Horizon USA, MS-2505)");
                }
            }
            if (target.exists() && !target.delete()) {
                part.delete();
                throw new IOException("cannot replace " + target.getName());
            }
            if (!part.renameTo(target)) {
                part.delete();
                throw new IOException("cannot finish " + target.getName());
            }
            done = fileBefore + entry.size;
        }

        incompleteMarker.delete();
        return count;
    }

    private static List<IsoEntry> listXdvdfsFiles(FileChannel channel, XdvdfsHeader header)
            throws IOException {
        List<IsoEntry> results = new ArrayList<>();
        Deque<DirTask> pending = new ArrayDeque<>();
        pending.push(new DirTask("", header.rootSector, header.rootSize));

        while (!pending.isEmpty()) {
            DirTask dir = pending.pop();
            if (dir.size == 0) continue;
            if (dir.size > MAX_DIR_TABLE_BYTES) {
                throw new IOException("XDVDFS directory table is unexpectedly large");
            }
            byte[] table = new byte[(int) dir.size];
            readFully(channel, header.partitionOffset + dir.sector * XDVDFS_SECTOR_SIZE,
                    table, 0, table.length);

            Deque<Integer> stack = new ArrayDeque<>();
            Set<Integer> seen = new HashSet<>();
            stack.push(0);
            while (!stack.isEmpty()) {
                int pos = stack.pop();
                if (!seen.add(pos) || pos < 0 || pos + 14 > table.length) continue;
                int left = u16LE(table, pos);
                int right = u16LE(table, pos + 2);
                if (left == 0xFFFF && right == 0xFFFF) continue;

                long start = u32LE(table, pos + 4);
                long length = u32LE(table, pos + 8);
                int attrs = table[pos + 12] & 0xFF;
                int nameLen = table[pos + 13] & 0xFF;
                if (pos + 14 + nameLen > table.length) continue;

                String name = new String(table, pos + 14, nameLen, StandardCharsets.ISO_8859_1);
                if (left != 0) stack.push(left * 4);
                if (right != 0) stack.push(right * 4);

                validateSegment(name);
                if (dir.prefix.isEmpty() && name.equalsIgnoreCase("$SystemUpdate")) {
                    continue;
                }
                String fullPath = dir.prefix + name;
                if ((attrs & 0x10) != 0) {
                    pending.push(new DirTask(fullPath + "/", start, length));
                } else {
                    results.add(new IsoEntry(fullPath, start, length));
                }
            }
        }
        return results;
    }

    // ---- Title Update 4 (.zip and STFS tu00000001_00000000) -------------

    static void importTitleUpdateZip(InputStream zipStream, File tu4Dir, File tempDir,
                                     File incompleteMarker, ProgressListener listener)
            throws IOException {
        if (listener != null) listener.onStatus("Scanning Title Update 4 archive…");
        tempDir.mkdirs();
        File stfsTemp = new File(tempDir, "tu4-stfs-" + System.nanoTime() + ".tmp");
        File stagingDir = new File(tempDir, "tu4-extracted-" + System.nanoTime());
        stagingDir.mkdirs();
        boolean foundStfs = false;
        Map<String, File> extractedFiles = new HashMap<>();

        try (ZipInputStream zis = new ZipInputStream(zipStream)) {
            ZipEntry entry;
            while ((entry = zis.getNextEntry()) != null) {
                if (entry.isDirectory()) continue;
                String safeName = baseName(entry.getName());
                if (safeName == null) continue;
                String lower = safeName.toLowerCase(Locale.ROOT);

                if (lower.equals(TU4_PACKAGE_NAME)) {
                    if (listener != null) listener.onStatus("Extracting Title Update 4 package…");
                    String hash = copyAndHashStream(zis, stfsTemp, TU4_PACKAGE_SIZE, listener);
                    verifyTu4Package(stfsTemp, hash);
                    foundStfs = true;
                    break;
                }

                ExpectedFile spec = TU4_FILES.get(lower);
                if (spec != null) {
                    File out = new File(stagingDir, spec.canonicalName);
                    String hash = copyAndHashStream(zis, out, spec.size, null);
                    verifyExpectedFile(spec, out, hash);
                    extractedFiles.put(lower, out);
                }
            }

            if (foundStfs) {
                importTitleUpdateStfsFile(stfsTemp, tu4Dir, incompleteMarker, listener);
                return;
            }

            if (extractedFiles.size() == TU4_FILES.size()) {
                installStagedTu4Files(stagingDir, tu4Dir, incompleteMarker, listener);
                return;
            }

            if (!extractedFiles.isEmpty()) {
                List<String> missing = new ArrayList<>();
                for (ExpectedFile spec : TU4_FILES.values()) {
                    if (!extractedFiles.containsKey(spec.canonicalName.toLowerCase(Locale.ROOT))) {
                        missing.add(spec.canonicalName);
                    }
                }
                throw new IOException("TU4 ZIP is missing required files: " + join(missing, ", "));
            }

            throw new IOException("ZIP does not contain Title Update 4 (" + TU4_PACKAGE_NAME
                    + " or default.xexp + media.zip)");
        } finally {
            stfsTemp.delete();
            deleteRecursive(stagingDir);
        }
    }

    static void importTitleUpdateStfsStream(InputStream in, File tu4Dir, File tempDir,
                                            File incompleteMarker, ProgressListener listener)
            throws IOException {
        tempDir.mkdirs();
        File stfsTemp = new File(tempDir, "tu4-stfs-" + System.nanoTime() + ".tmp");
        try {
            if (listener != null) listener.onStatus("Reading Title Update 4 package…");
            String hash = copyAndHashStream(in, stfsTemp, TU4_PACKAGE_SIZE, listener);
            verifyTu4Package(stfsTemp, hash);
            importTitleUpdateStfsFile(stfsTemp, tu4Dir, incompleteMarker, listener);
        } finally {
            stfsTemp.delete();
        }
    }

    static void importTitleUpdateStfsFile(File stfsFile, File tu4Dir, File incompleteMarker,
                                          ProgressListener listener) throws IOException {
        if (listener != null) listener.onStatus("Verifying Title Update 4 package…");
        verifyTu4Package(stfsFile, sha256File(stfsFile));

        if (listener != null) listener.onStatus("Unpacking Title Update 4 STFS container…");
        File stagingDir = new File(tu4Dir.getParentFile(), "title-update-v4.staging-" + System.nanoTime());
        stagingDir.mkdirs();
        try (FileInputStream fis = new FileInputStream(stfsFile);
             FileChannel channel = fis.getChannel()) {
            StfsReader reader = new StfsReader(channel);
            List<StfsEntry> entries = reader.listRootFiles();

            Set<String> foundNames = new HashSet<>();
            long totalBytes = 0;
            for (StfsEntry entry : entries) {
                ExpectedFile spec = TU4_FILES.get(entry.name.toLowerCase(Locale.ROOT));
                if (spec == null) {
                    throw new IOException("unexpected file in TU4 package: " + entry.name);
                }
                if (entry.length != spec.size) {
                    throw new IOException("TU4 file size mismatch: " + spec.canonicalName);
                }
                foundNames.add(spec.canonicalName.toLowerCase(Locale.ROOT));
                totalBytes += entry.length;
            }
            if (foundNames.size() != TU4_FILES.size()) {
                throw new IOException("TU4 package does not contain all four expected files");
            }

            long done = 0;
            int count = entries.size();
            for (int i = 0; i < count; i++) {
                StfsEntry entry = entries.get(i);
                ExpectedFile spec = TU4_FILES.get(entry.name.toLowerCase(Locale.ROOT));
                File out = new File(stagingDir, spec.canonicalName);
                String hash = reader.extractFile(entry, out);
                verifyExpectedFile(spec, out, hash);
                done += entry.length;
                if (listener != null) listener.onProgress(done, totalBytes, i + 1, count);
            }

            installStagedTu4Files(stagingDir, tu4Dir, incompleteMarker, listener);
        } finally {
            deleteRecursive(stagingDir);
        }
    }

    private static void verifyTu4Package(File file, String actualSha256) throws IOException {
        if (file.length() != TU4_PACKAGE_SIZE
                || !TU4_PACKAGE_SHA256.equalsIgnoreCase(actualSha256)) {
            throw new IOException("unsupported Title Update package (expected FH1 World v4 "
                    + TU4_PACKAGE_NAME + ", " + TU4_PACKAGE_SIZE + " bytes)");
        }
    }

    private static void verifyExpectedFile(ExpectedFile spec, File file, String actualSha256)
            throws IOException {
        if (file.length() != spec.size || !spec.sha256.equalsIgnoreCase(actualSha256)) {
            throw new IOException("Title Update 4 file failed verification: " + spec.canonicalName);
        }
    }

    private static void installStagedTu4Files(File stagingDir, File tu4Dir,
                                              File incompleteMarker, ProgressListener listener)
            throws IOException {
        if (listener != null) listener.onStatus("Installing Title Update 4…");
        tu4Dir.mkdirs();
        incompleteMarker.getParentFile().mkdirs();
        new FileOutputStream(incompleteMarker).close();

        long total = 0;
        for (ExpectedFile spec : TU4_FILES.values()) total += spec.size;
        long done = 0;
        int index = 0;
        int count = TU4_FILES.size();
        for (ExpectedFile spec : TU4_FILES.values()) {
            index++;
            File src = new File(stagingDir, spec.canonicalName);
            File dst = new File(tu4Dir, spec.canonicalName);
            File part = new File(dst.getPath() + ".part");
            try (InputStream in = new FileInputStream(src);
                 OutputStream out = new FileOutputStream(part)) {
                byte[] buf = new byte[1 << 17];
                for (int read; (read = in.read(buf)) > 0; ) {
                    out.write(buf, 0, read);
                }
            }
            if (part.length() != spec.size) {
                part.delete();
                throw new IOException("incomplete write of " + spec.canonicalName);
            }
            if (dst.exists() && !dst.delete()) {
                part.delete();
                throw new IOException("cannot replace " + spec.canonicalName);
            }
            if (!part.renameTo(dst)) {
                part.delete();
                throw new IOException("cannot install " + spec.canonicalName);
            }
            done += spec.size;
            if (listener != null) listener.onProgress(done, total, index, count);
        }
        incompleteMarker.delete();
    }

    // ---- STFS reader (Xbox 360 LIVE / PIRS / CON) -----------------------

    private static final class StfsEntry {
        final String name;
        final int startBlock;
        final long length;
        final boolean contiguous;

        StfsEntry(String name, int startBlock, long length, boolean contiguous) {
            this.name = name;
            this.startBlock = startBlock;
            this.length = length;
            this.contiguous = contiguous;
        }
    }

    private static final class StfsReader {
        private final FileChannel channel;
        private final long dataBaseOffset;
        private final boolean readOnlyFormat;
        private final boolean rootActiveIndex;
        private final int blocksPerHashTable;
        private final int blockStep0;
        private final int blockStep1;
        private final int fileTableBlockCount;
        private final int fileTableStartBlock;
        private final int totalBlockCount;
        private final Map<Long, byte[]> hashCache = new HashMap<>();

        StfsReader(FileChannel channel) throws IOException {
            this.channel = channel;
            if (channel.size() < 0x971A) {
                throw new IOException("file is too small to be an Xbox 360 STFS container");
            }
            byte[] hdr = new byte[0x3B0];
            readFully(channel, 0, hdr, 0, hdr.length);
            if (!isStfsMagic(hdr)) {
                throw new IOException("not an Xbox 360 STFS container (missing LIVE/PIRS/CON magic)");
            }
            long headerSize = u32BE(hdr, 0x340) & 0xFFFFFFFFL;
            this.dataBaseOffset = (headerSize + (STFS_BLOCK_SIZE - 1L)) & ~(STFS_BLOCK_SIZE - 1L);

            int volumeType = u32BE(hdr, 0x3A9);
            if (volumeType != 0) {
                throw new IOException("unsupported XContent volume type (expected STFS)");
            }

            // StfsVolumeDescriptor at offset 0x379 (length 0x24)
            int vd = 0x379;
            if ((hdr[vd] & 0xFF) != 0x24) {
                throw new IOException("invalid STFS volume descriptor length");
            }
            int flags = hdr[vd + 2] & 0xFF;
            this.readOnlyFormat = (flags & 1) != 0;
            this.rootActiveIndex = (flags & 2) != 0;
            this.blocksPerHashTable = readOnlyFormat ? 1 : 2;
            this.blockStep0 = STFS_L0_BLOCKS + blocksPerHashTable;
            this.blockStep1 = STFS_L1_BLOCKS + (STFS_L0_BLOCKS + 1) * blocksPerHashTable;
            this.fileTableBlockCount = u16LE(hdr, vd + 3);
            this.fileTableStartBlock = u24LE(hdr, vd + 5);
            this.totalBlockCount = u32BE(hdr, vd + 28);
        }

        List<StfsEntry> listRootFiles() throws IOException {
            List<StfsEntry> files = new ArrayList<>();
            byte[] dirBlock = new byte[STFS_BLOCK_SIZE];
            int blockIndex = fileTableStartBlock;
            for (int b = 0; b < fileTableBlockCount; b++) {
                long offset = blockToOffset(blockIndex);
                readFully(channel, offset, dirBlock, 0, STFS_BLOCK_SIZE);
                for (int m = 0; m < 64; m++) {
                    int off = m * 0x40;
                    if (dirBlock[off] == 0) break;
                    int flags = dirBlock[off + 40] & 0xFF;
                    int nameLen = flags & 0x3F;
                    boolean contiguous = (flags & 0x40) != 0;
                    boolean isDir = (flags & 0x80) != 0;
                    String name = new String(dirBlock, off, nameLen, StandardCharsets.ISO_8859_1);
                    int startBlock = u24LE(dirBlock, off + 47);
                    int dirIndex = u16BE(dirBlock, off + 50);
                    long length = u32BE(dirBlock, off + 52) & 0xFFFFFFFFL;
                    if (!isDir && dirIndex == 0xFFFF) {
                        files.add(new StfsEntry(name, startBlock, length, contiguous));
                    }
                }
                blockIndex = nextBlock(blockIndex);
                if (blockIndex == STFS_END_OF_CHAIN) break;
            }
            return files;
        }

        String extractFile(StfsEntry entry, File outputFile) throws IOException {
            MessageDigest md = newSha256();
            byte[] blockBuf = new byte[STFS_BLOCK_SIZE];
            long remaining = entry.length;
            int blockIndex = entry.startBlock;
            try (OutputStream out = new FileOutputStream(outputFile)) {
                while (remaining > 0 && blockIndex != STFS_END_OF_CHAIN) {
                    int toCopy = (int) Math.min(STFS_BLOCK_SIZE, remaining);
                    readFully(channel, blockToOffset(blockIndex), blockBuf, 0, toCopy);
                    out.write(blockBuf, 0, toCopy);
                    md.update(blockBuf, 0, toCopy);
                    remaining -= toCopy;
                    if (remaining > 0) {
                        int next = nextBlock(blockIndex);
                        if (next == STFS_END_OF_CHAIN && entry.contiguous) {
                            blockIndex = blockIndex + 1;
                        } else {
                            blockIndex = next;
                        }
                    }
                }
            }
            if (remaining != 0) {
                outputFile.delete();
                throw new IOException("truncated STFS block chain for " + entry.name);
            }
            return toHex(md.digest());
        }

        private long blockToOffset(long blockIndex) {
            long base = STFS_L0_BLOCKS;
            long block = blockIndex;
            for (int i = 0; i < 3; i++) {
                block += ((blockIndex + base) / base) * blocksPerHashTable;
                if (blockIndex < base) break;
                base *= STFS_L0_BLOCKS;
            }
            return dataBaseOffset + (block << 12);
        }

        private long hashBlockOffset(int blockIndex, int level) {
            long block;
            if (level == 0) {
                if (blockIndex < STFS_L0_BLOCKS) {
                    block = 0;
                } else {
                    block = (long) (blockIndex / STFS_L0_BLOCKS) * blockStep0;
                    block += (long) ((blockIndex / STFS_L1_BLOCKS) + 1) * blocksPerHashTable;
                    if (blockIndex >= STFS_L1_BLOCKS) {
                        block += blocksPerHashTable;
                    }
                }
            } else if (level == 1) {
                if (blockIndex < STFS_L1_BLOCKS) {
                    block = blockStep0;
                } else {
                    block = (long) (blockIndex / STFS_L1_BLOCKS) * blockStep1 + blocksPerHashTable;
                }
            } else {
                block = blockStep1;
            }
            return dataBaseOffset + (block << 12);
        }

        private int nextBlock(int blockIndex) throws IOException {
            long l0Offset = hashBlockOffset(blockIndex, 0);
            byte[] l0Table = hashCache.get(l0Offset);
            if (l0Table == null) {
                int secondaryOffset = rootActiveIndex ? STFS_BLOCK_SIZE : 0;
                if (readOnlyFormat) {
                    secondaryOffset = 0;
                } else if (totalBlockCount > STFS_L0_BLOCKS) {
                    long l1Offset = hashBlockOffset(blockIndex, 1);
                    byte[] l1Table = hashCache.get(l1Offset);
                    if (l1Table == null) {
                        if (totalBlockCount > STFS_L1_BLOCKS) {
                            long l2Offset = hashBlockOffset(blockIndex, 2);
                            byte[] l2Table = hashCache.get(l2Offset);
                            if (l2Table == null) {
                                l2Table = new byte[STFS_BLOCK_SIZE];
                                readFully(channel, l2Offset + secondaryOffset, l2Table, 0, STFS_BLOCK_SIZE);
                                hashCache.put(l2Offset, l2Table);
                            }
                            int rec2 = (blockIndex / STFS_L1_BLOCKS) % STFS_L0_BLOCKS;
                            int info2 = u32BE(l2Table, rec2 * 24 + 20);
                            secondaryOffset = (info2 & 0x40000000) != 0 ? STFS_BLOCK_SIZE : 0;
                        }
                        l1Table = new byte[STFS_BLOCK_SIZE];
                        readFully(channel, l1Offset + secondaryOffset, l1Table, 0, STFS_BLOCK_SIZE);
                        hashCache.put(l1Offset, l1Table);
                    }
                    int rec1 = (blockIndex / STFS_L0_BLOCKS) % STFS_L0_BLOCKS;
                    int info1 = u32BE(l1Table, rec1 * 24 + 20);
                    secondaryOffset = (info1 & 0x40000000) != 0 ? STFS_BLOCK_SIZE : 0;
                }
                l0Table = new byte[STFS_BLOCK_SIZE];
                readFully(channel, l0Offset + secondaryOffset, l0Table, 0, STFS_BLOCK_SIZE);
                hashCache.put(l0Offset, l0Table);
            }
            int rec0 = blockIndex % STFS_L0_BLOCKS;
            int info0 = u32BE(l0Table, rec0 * 24 + 20);
            return info0 & 0xFFFFFF;
        }
    }

    // ---- Helpers --------------------------------------------------------

    private static String copyAndHashStream(InputStream in, File dest, long expectedTotal,
                                            ProgressListener listener) throws IOException {
        MessageDigest md = newSha256();
        byte[] buf = new byte[1 << 17];
        long written = 0;
        try (OutputStream out = new FileOutputStream(dest)) {
            for (int read; (read = in.read(buf)) > 0; ) {
                out.write(buf, 0, read);
                md.update(buf, 0, read);
                written += read;
                if (listener != null && expectedTotal > 0) {
                    listener.onProgress(Math.min(written, expectedTotal), expectedTotal, 1, 1);
                }
            }
        }
        return toHex(md.digest());
    }

    static String sha256File(File file) throws IOException {
        MessageDigest md = newSha256();
        byte[] buf = new byte[1 << 18];
        try (InputStream in = new FileInputStream(file)) {
            for (int read; (read = in.read(buf)) > 0; ) {
                md.update(buf, 0, read);
            }
        }
        return toHex(md.digest());
    }

    private static MessageDigest newSha256() {
        try {
            return MessageDigest.getInstance("SHA-256");
        } catch (NoSuchAlgorithmException error) {
            throw new IllegalStateException(error);
        }
    }

    private static String toHex(byte[] digest) {
        char[] hex = "0123456789ABCDEF".toCharArray();
        char[] out = new char[digest.length * 2];
        for (int i = 0; i < digest.length; i++) {
            int v = digest[i] & 0xFF;
            out[i * 2] = hex[v >>> 4];
            out[i * 2 + 1] = hex[v & 0x0F];
        }
        return new String(out);
    }

    private static void readFully(FileChannel channel, long position, byte[] dst, int off, int len)
            throws IOException {
        ByteBuffer bb = ByteBuffer.wrap(dst, off, len);
        long pos = position;
        while (bb.hasRemaining()) {
            int read = channel.read(bb, pos);
            if (read <= 0) {
                throw new EOFException("unexpected end of file at offset " + pos);
            }
            pos += read;
        }
    }

    private static boolean startsWith(byte[] data, byte[] prefix) {
        if (data.length < prefix.length) return false;
        for (int i = 0; i < prefix.length; i++) {
            if (data[i] != prefix[i]) return false;
        }
        return true;
    }

    private static int u16LE(byte[] b, int off) {
        return (b[off] & 0xFF) | ((b[off + 1] & 0xFF) << 8);
    }

    private static int u16BE(byte[] b, int off) {
        return ((b[off] & 0xFF) << 8) | (b[off + 1] & 0xFF);
    }

    private static int u24LE(byte[] b, int off) {
        return (b[off] & 0xFF) | ((b[off + 1] & 0xFF) << 8) | ((b[off + 2] & 0xFF) << 16);
    }

    private static long u32LE(byte[] b, int off) {
        return (b[off] & 0xFFL)
                | ((b[off + 1] & 0xFFL) << 8)
                | ((b[off + 2] & 0xFFL) << 16)
                | ((b[off + 3] & 0xFFL) << 24);
    }

    private static int u32BE(byte[] b, int off) {
        return ((b[off] & 0xFF) << 24)
                | ((b[off + 1] & 0xFF) << 16)
                | ((b[off + 2] & 0xFF) << 8)
                | (b[off + 3] & 0xFF);
    }

    private static void validateSegment(String name) throws IOException {
        if (name.isEmpty() || name.equals(".") || name.equals("..")
                || name.indexOf('/') >= 0 || name.indexOf('\\') >= 0 || name.indexOf(':') >= 0) {
            throw new IOException("unsafe archive path segment: " + name);
        }
        for (int i = 0; i < name.length(); i++) {
            if (name.charAt(i) < 32) {
                throw new IOException("unsafe archive path character");
            }
        }
    }

    private static File safeChild(File root, String guestPath) throws IOException {
        String normalized = guestPath.replace('\\', '/');
        String[] parts = normalized.split("/");
        File current = root;
        for (String part : parts) {
            validateSegment(part);
            current = new File(current, part);
        }
        String rootCanon = root.getCanonicalPath();
        String childCanon = current.getCanonicalPath();
        if (!childCanon.startsWith(rootCanon + File.separator)) {
            throw new IOException("path escapes destination: " + guestPath);
        }
        return current;
    }

    private static String baseName(String zipEntryName) {
        if (zipEntryName == null) return null;
        String norm = zipEntryName.replace('\\', '/');
        if (norm.contains("..") || norm.startsWith("/") || norm.contains(":")) return null;
        int slash = norm.lastIndexOf('/');
        String name = slash >= 0 ? norm.substring(slash + 1) : norm;
        return name.isEmpty() ? null : name;
    }

    private static void deleteRecursive(File file) {
        if (file == null || !file.exists()) return;
        if (file.isDirectory()) {
            File[] children = file.listFiles();
            if (children != null) {
                for (File child : children) deleteRecursive(child);
            }
        }
        file.delete();
    }

    private static String join(List<String> items, String sep) {
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < items.size(); i++) {
            if (i > 0) sb.append(sep);
            sb.append(items.get(i));
        }
        return sb.toString();
    }

    private static String formatSize(long bytes) {
        if (bytes >= (1L << 30)) return String.format(Locale.ROOT, "%.1f GB", bytes / (double) (1L << 30));
        if (bytes >= (1L << 20)) return String.format(Locale.ROOT, "%.1f MB", bytes / (double) (1L << 20));
        return String.format(Locale.ROOT, "%.1f KB", bytes / 1024.0);
    }
}
