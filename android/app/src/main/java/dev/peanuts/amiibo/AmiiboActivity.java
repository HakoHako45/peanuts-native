package dev.peanuts.amiibo;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.DatePickerDialog;
import android.app.TimePickerDialog;
import android.content.ClipData;
import android.content.Intent;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Toast;

import dev.peanuts.Bridge;
import dev.peanuts.ui.PUi;

import java.util.Calendar;
import java.util.List;

/**
 * Settings › Console › Amiibo shelf (and launched from the in-game Amiibo tab for importing .bin files or key_retail.bin).
 */
public final class AmiiboActivity extends Activity {
    private static final int REQ_KEY = 7101, REQ_BINS = 7102;
    private LinearLayout rootBox;
    private PUi.Setting clockRow;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final Runnable tick = this::tickClock;

    public static void open(Activity from) {
        from.startActivity(new Intent(from, AmiiboActivity.class));
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        ScrollView sv = new ScrollView(this);
        rootBox = new LinearLayout(this);
        rootBox.setOrientation(LinearLayout.VERTICAL);
        int pad = PUi.dp(this, 16);
        rootBox.setPadding(pad, pad, pad, pad);
        sv.addView(rootBox);
        setContentView(sv);
        setTitle("Amiibo shelf");
        rebuild();
    }

    @Override
    protected void onResume() {
        super.onResume();
        ui.removeCallbacks(tick);
        ui.post(tick);
    }

    @Override
    protected void onPause() {
        super.onPause();
        ui.removeCallbacks(tick);
    }

    private void tickClock() {
        if (clockRow != null) {
            long off = AmiiboStore.timeOffsetSec(this);
            clockRow.value(AmiiboStore.formatSwitchClock(off) + "  (" + AmiiboStore.formatOffset(off) + ")");
        }
        ui.postDelayed(tick, 1000);
    }

    private void rebuild() {
        rootBox.removeAllViews();
        PUi.add(rootBox, PUi.section(this, "Switch clock"), 8);
        LinearLayout clkCard = PUi.add(rootBox, PUi.listCard(this), 14);
        long off = AmiiboStore.timeOffsetSec(this);
        clockRow = new PUi.Setting(this, "🕒", "Virtual Switch clock", v -> pickCustomDateTime())
                .value(AmiiboStore.formatSwitchClock(off) + "  (" + AmiiboStore.formatOffset(off) + ")")
                .chevron(this);
        clkCard.addView(clockRow.view);
        clkCard.addView(new PUi.Setting(this, "⏩", "Advance +1 day", v -> shiftOffset(86400L)).view);
        clkCard.addView(new PUi.Setting(this, "⏪", "Back -1 day", v -> shiftOffset(-86400L)).view);
        clkCard.addView(new PUi.Setting(this, "🔄", "Sync to Android phone clock", v -> setOffset(0L)).view);

        PUi.add(rootBox, PUi.section(this, "Encryption key"), 8);
        LinearLayout keyCard = PUi.add(rootBox, PUi.listCard(this), 14);
        boolean hasKey = AmiiboStore.hasKeys(this);
        keyCard.addView(new PUi.Setting(this, "🔑", "key_retail.bin", v -> pickKeyFile())
                .value(hasKey ? PUi.joined("Loaded (160 bytes)", "tap to replace") : PUi.joined("Required to decrypt .bin amiibos", "tap to import"))
                .chevron(this).view);

        PUi.add(rootBox, PUi.section(this, "Amiibo shelf"), 8);
        LinearLayout shelfCard = PUi.add(rootBox, PUi.listCard(this), 12);
        shelfCard.addView(new PUi.Setting(this, "➕", "Import .bin files", v -> pickBinFiles())
                .value("Select one or multiple NTAG215 .bin dumps")
                .chevron(this).view);

        List<AmiiboStore.Entry> list = AmiiboStore.list(this);
        if (list.isEmpty()) {
            PUi.add(shelfCard, PUi.body(this, "No amiibos imported yet. Tap Import .bin files above."), 8);
        } else {
            for (AmiiboStore.Entry e : list) {
                shelfCard.addView(new PUi.Setting(this, "🏷️", e.name, v -> itemMenu(e))
                        .value(e.series)
                        .chevron(this).view);
            }
        }
    }

    private void shiftOffset(long deltaSec) { setOffset(AmiiboStore.timeOffsetSec(this) + deltaSec); }

    private void setOffset(long newOffset) {
        AmiiboStore.timeOffsetSec(this, newOffset);
        Bridge.timeOffsetSetSafe(newOffset);
        tickClock();
        Toast.makeText(this, AmiiboStore.formatOffset(newOffset), Toast.LENGTH_SHORT).show();
    }

    private void pickCustomDateTime() {
        Calendar cal = Calendar.getInstance();
        cal.setTimeInMillis(System.currentTimeMillis() + AmiiboStore.timeOffsetSec(this) * 1000L);
        new DatePickerDialog(this, (dp, y, m, d) -> {
            new TimePickerDialog(this, (tp, hh, mm) -> {
                Calendar target = Calendar.getInstance();
                target.set(y, m, d, hh, mm, 0);
                setOffset((target.getTimeInMillis() - System.currentTimeMillis()) / 1000L);
            }, cal.get(Calendar.HOUR_OF_DAY), cal.get(Calendar.MINUTE), true).show();
        }, cal.get(Calendar.YEAR), cal.get(Calendar.MONTH), cal.get(Calendar.DAY_OF_MONTH)).show();
    }

    private void pickKeyFile() {
        startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), REQ_KEY);
    }

    private void pickBinFiles() {
        startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*").putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true), REQ_BINS);
    }

    private void itemMenu(AmiiboStore.Entry e) {
        String[] items = {"Rename", "Delete"};
        new AlertDialog.Builder(this).setTitle(e.name).setItems(items, (d, which) -> {
            if (which == 0) {
                EditText ed = new EditText(this);
                ed.setText(e.name);
                new AlertDialog.Builder(this).setTitle("Rename amiibo").setView(ed)
                        .setPositiveButton("Save", (dd, w) -> { AmiiboStore.rename(this, e.id, ed.getText().toString()); rebuild(); })
                        .setNegativeButton("Cancel", null).show();
            } else {
                PUi.confirmDanger(this, "Remove from shelf?", "Delete " + e.name + " from Peanuts storage?", "Delete", () -> {
                    AmiiboStore.delete(this, e.id);
                    rebuild();
                });
            }
        }).setNegativeButton("Cancel", null).show();
    }

    @Override
    protected void onActivityResult(int req, int res, Intent data) {
        super.onActivityResult(req, res, data);
        if (res != RESULT_OK || data == null) return;
        if (req == REQ_KEY && data.getData() != null) {
            try {
                if (AmiiboStore.importKeys(this, data.getData())) {
                    byte[] k = AmiiboStore.loadKeys(this);
                    if (k != null) Bridge.amiiboSetKeysSafe(k);
                    Toast.makeText(this, "key_retail.bin imported!", Toast.LENGTH_SHORT).show();
                } else {
                    Toast.makeText(this, "Invalid file: key_retail.bin must be exactly 160 bytes", Toast.LENGTH_LONG).show();
                }
            } catch (Exception e) {
                Toast.makeText(this, "Failed: " + e.getMessage(), Toast.LENGTH_LONG).show();
            }
            rebuild();
        } else if (req == REQ_BINS) {
            int ok = 0, fail = 0;
            ClipData clip = data.getClipData();
            if (clip != null) {
                for (int i = 0; i < clip.getItemCount(); i++) {
                    try { AmiiboStore.importBin(this, clip.getItemAt(i).getUri()); ok++; } catch (Exception e) { fail++; }
                }
            } else if (data.getData() != null) {
                try { AmiiboStore.importBin(this, data.getData()); ok++; } catch (Exception e) { fail++; }
            }
            Toast.makeText(this, "Imported " + ok + (fail > 0 ? " (" + fail + " skipped)" : ""), Toast.LENGTH_SHORT).show();
            rebuild();
        }
    }
}
