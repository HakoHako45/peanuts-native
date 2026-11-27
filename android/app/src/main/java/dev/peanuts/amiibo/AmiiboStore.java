package dev.peanuts.amiibo;

import android.content.Context;
import android.content.SharedPreferences;
import android.database.Cursor;
import android.net.Uri;
import android.provider.OpenableColumns;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * Stores key_retail.bin, imported NTAG215 .bin Amiibo files, shelf metadata, and the user's live Switch clock offset.
 */
public final class AmiiboStore {
    private AmiiboStore() {}

    public static final int KEY_SIZE = 160;
    public static final int TAG_MIN = 532, TAG_SIZE = 540, TAG_MAX = 572;

    /** One imported Amiibo entry on the shelf. */
    public static final class Entry {
        public String id;
        public String name;
        public String amiiboId;
        public String series;
    }

    private static SharedPreferences prefs(Context c) {
        return c.getSharedPreferences("peanuts", Context.MODE_PRIVATE);
    }

    public static File keysFile(Context c) {
        return new File(new File(c.getFilesDir(), "keys"), "key_retail.bin");
    }

    public static boolean hasKeys(Context c) {
        File f = keysFile(c);
        return f.isFile() && f.length() == KEY_SIZE;
    }

    public static byte[] loadKeys(Context c) {
        File f = keysFile(c);
        if (!f.isFile() || f.length() != KEY_SIZE) return null;
        try { return Files.readAllBytes(f.toPath()); } catch (IOException e) { return null; }
    }

    public static boolean importKeys(Context c, Uri uri) throws IOException {
        byte[] raw = readUriBytes(c, uri, 1024);
        if (raw.length != KEY_SIZE) return false;
        File dst = keysFile(c);
        dst.getParentFile().mkdirs();
        writeAtomic(dst, raw);
        return true;
    }

    public static File shelfDir(Context c) {
        File d = new File(c.getFilesDir(), "amiibos");
        d.mkdirs();
        return d;
    }

    private static File indexFile(Context c) {
        return new File(shelfDir(c), "shelf.json");
    }

    public static File tagFile(Context c, String id) {
        return new File(shelfDir(c), id);
    }

    public static List<Entry> list(Context c) {
        List<Entry> out = new ArrayList<>();
        File idx = indexFile(c);
        if (idx.isFile()) {
            try {
                String txt = new String(Files.readAllBytes(idx.toPath()), StandardCharsets.UTF_8);
                JSONArray arr = new JSONArray(txt);
                for (int i = 0; i < arr.length(); i++) {
                    JSONObject o = arr.getJSONObject(i);
                    Entry e = new Entry();
                    e.id = o.optString("id", "");
                    e.name = o.optString("name", e.id);
                    e.amiiboId = o.optString("amiiboId", "");
                    e.series = o.optString("series", "");
                    if (!e.id.isEmpty() && tagFile(c, e.id).isFile()) out.add(e);
                }
            } catch (Exception ignored) {}
        }
        return out;
    }

    private static void saveList(Context c, List<Entry> entries) {
        try {
            JSONArray arr = new JSONArray();
            for (Entry e : entries) {
                JSONObject o = new JSONObject();
                o.put("id", e.id);
                o.put("name", e.name);
                o.put("amiiboId", e.amiiboId);
                o.put("series", e.series);
                arr.put(o);
            }
            writeAtomic(indexFile(c), arr.toString(2).getBytes(StandardCharsets.UTF_8));
        } catch (Exception ignored) {}
    }

    public static Entry importBin(Context c, Uri uri) throws IOException {
        byte[] raw = readUriBytes(c, uri, 4096);
        if (raw.length < TAG_MIN || raw.length > TAG_MAX) {
            throw new IOException("Expected a 532-572 byte Amiibo .bin (got " + raw.length + " bytes)");
        }
        byte[] norm = new byte[TAG_SIZE];
        System.arraycopy(raw, 0, norm, 0, Math.min(raw.length, TAG_SIZE));

        String display = displayName(c, uri);
        if (display == null || display.isEmpty()) display = "amiibo.bin";
        String baseName = display.replaceFirst("(?i)\\.bin$", "").replace('_', ' ').trim();
        if (baseName.isEmpty()) baseName = "Amiibo";

        String hexId = extractAmiiboIdHex(norm);
        String series = describeAmiiboId(norm);

        String safeBase = baseName.replaceAll("[^A-Za-z0-9._-]+", "_");
        if (safeBase.length() > 40) safeBase = safeBase.substring(0, 40);
        String fileId = safeBase + "_" + Long.toHexString(System.currentTimeMillis() & 0xFFFFFL) + ".bin";
        while (tagFile(c, fileId).exists()) fileId = safeBase + "_" + Long.toHexString(System.nanoTime() & 0xFFFFFL) + ".bin";

        writeAtomic(tagFile(c, fileId), norm);

        List<Entry> entries = list(c);
        Entry e = new Entry();
        e.id = fileId;
        e.name = baseName;
        e.amiiboId = hexId;
        e.series = series;
        entries.add(e);
        saveList(c, entries);
        return e;
    }

    public static void rename(Context c, String id, String newName) {
        String clean = newName == null ? "" : newName.trim();
        if (clean.isEmpty()) return;
        List<Entry> entries = list(c);
        for (Entry e : entries) {
            if (e.id.equals(id)) { e.name = clean; break; }
        }
        saveList(c, entries);
    }

    public static void delete(Context c, String id) {
        tagFile(c, id).delete();
        List<Entry> entries = list(c);
        entries.removeIf(e -> e.id.equals(id));
        saveList(c, entries);
    }

    public static byte[] readTag(Context c, Entry e) {
        try { return Files.readAllBytes(tagFile(c, e.id).toPath()); } catch (IOException ex) { return null; }
    }

    public static boolean writeBack(String path, byte[] data540) {
        if (path == null || path.isEmpty() || data540 == null || data540.length < TAG_MIN) return false;
        try {
            writeAtomic(new File(path), data540);
            return true;
        } catch (IOException e) {
            return false;
        }
    }

    public static String summary(Context c) {
        int n = list(c).size();
        String k = hasKeys(c) ? "Keys ready" : "No key_retail.bin";
        return k + ", " + n + (n == 1 ? " amiibo" : " amiibos");
    }

    public static long timeOffsetSec(Context c) { return prefs(c).getLong("amiibo_time_offset_sec", 0L); }
    public static void timeOffsetSec(Context c, long offsetSec) { prefs(c).edit().putLong("amiibo_time_offset_sec", offsetSec).apply(); }
    public static boolean closeOnTap(Context c) { return prefs(c).getBoolean("amiibo_close_on_tap", true); }
    public static void closeOnTap(Context c, boolean on) { prefs(c).edit().putBoolean("amiibo_close_on_tap", on).apply(); }
    public static boolean autoRemoveAfterScan(Context c) { return prefs(c).getBoolean("amiibo_auto_remove", true); }
    public static void autoRemoveAfterScan(Context c, boolean on) { prefs(c).edit().putBoolean("amiibo_auto_remove", on).apply(); }

    public static String formatSwitchClock(long offsetSec) {
        long ms = System.currentTimeMillis() + offsetSec * 1000L;
        return new SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.US).format(new Date(ms));
    }

    public static String formatOffset(long offsetSec) {
        if (offsetSec == 0) return "Synced to phone clock";
        String sign = offsetSec >= 0 ? "+" : "-";
        long abs = Math.abs(offsetSec);
        long days = abs / 86400, hrs = (abs % 86400) / 3600, mins = (abs % 3600) / 60;
        StringBuilder sb = new StringBuilder(sign);
        if (days > 0) sb.append(days).append("d ");
        if (hrs > 0 || days > 0) sb.append(hrs).append("h ");
        sb.append(mins).append("m");
        return sb.toString().trim();
    }

    private static byte[] readUriBytes(Context c, Uri uri, int maxBytes) throws IOException {
        try (InputStream in = c.getContentResolver().openInputStream(uri)) {
            if (in == null) throw new IOException("Cannot open selected file");
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] buf = new byte[1024];
            int n;
            while ((n = in.read(buf)) > 0) {
                if (out.size() + n > maxBytes) throw new IOException("File too large");
                out.write(buf, 0, n);
            }
            return out.toByteArray();
        }
    }

    private static void writeAtomic(File dst, byte[] data) throws IOException {
        File tmp = new File(dst.getParentFile(), dst.getName() + ".tmp");
        try (FileOutputStream fos = new FileOutputStream(tmp)) {
            fos.write(data);
            fos.getFD().sync();
        }
        Files.move(tmp.toPath(), dst.toPath(), StandardCopyOption.REPLACE_EXISTING);
    }

    private static String displayName(Context c, Uri u) {
        try (Cursor cur = c.getContentResolver().query(u, null, null, null, null)) {
            if (cur != null && cur.moveToFirst()) {
                int idx = cur.getColumnIndex(OpenableColumns.DISPLAY_NAME);
                if (idx >= 0) return cur.getString(idx);
            }
        } catch (Exception ignored) {}
        String lp = u.getLastPathSegment();
        return lp == null ? null : lp.substring(lp.lastIndexOf('/') + 1);
    }

    public static String extractAmiiboIdHex(byte[] tag) {
        if (tag == null || tag.length < 0x5C) return "";
        StringBuilder sb = new StringBuilder(16);
        for (int i = 0; i < 8; i++) sb.append(String.format(Locale.US, "%02X", tag[0x54 + i] & 0xFF));
        return sb.toString();
    }

    private static final Map<Integer, String> SERIES = new LinkedHashMap<>();
    static {
        SERIES.put(0x000, "Super Mario"); SERIES.put(0x001, "Super Mario"); SERIES.put(0x002, "Yoshi");
        SERIES.put(0x004, "Super Smash Bros."); SERIES.put(0x005, "Legend of Zelda"); SERIES.put(0x006, "Animal Crossing");
        SERIES.put(0x007, "Pokemon"); SERIES.put(0x008, "Splatoon"); SERIES.put(0x009, "Kirby");
        SERIES.put(0x00A, "Shovel Knight"); SERIES.put(0x00C, "Metroid"); SERIES.put(0x00D, "Fire Emblem");
        SERIES.put(0x00E, "Xenoblade"); SERIES.put(0x019, "Monster Hunter"); SERIES.put(0x032, "Street Fighter");
    }

    public static String describeAmiiboId(byte[] tag) {
        if (tag == null || tag.length < 0x5C) return "";
        int b0 = tag[0x54] & 0xFF, b1 = tag[0x55] & 0xFF;
        int gameSeries = (b0 << 2) | ((b1 >> 6) & 0x03);
        String sName = SERIES.get(gameSeries);
        if (sName == null) sName = SERIES.get(tag[0x5A] & 0xFF);
        String hex = extractAmiiboIdHex(tag);
        return (sName != null ? sName + ", " : "") + hex.substring(0, 8) + "-" + hex.substring(8);
    }
}
