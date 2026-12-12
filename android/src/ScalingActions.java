package org.openamalur.originalengine;

import android.app.Activity;
import android.app.AlertDialog;
import android.graphics.drawable.GradientDrawable;
import android.os.Process;
import android.view.Gravity;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;

final class ScalingActions {
    static final String TITLE = "Scaling";
    private static final int[] UPSCALER_VALUES = {0, 1, 3, 4, 2};
    private static final String[] UPSCALER_LABELS = {
            "Android Hardware (Default)",
            "SGSR v1 (Fast Spatial)",
            "SGSR v2 (Temporal)",
            "NPU (Hexagon QuickSRNet)",
            "FSR 1.0 (EASU + RCAS)",
    };
    private static final int[] SCALE_VALUES = {100, 75, 50};
    private static final String[] SCALE_LABELS = {
            "100% (Native)",
            "75% (Quality)",
            "50% (Performance)",
    };

    private final Activity activity;

    ScalingActions(Activity activity) {
        this.activity = activity;
    }

    void show() {
        File storage = GameStorage.root(activity);
        int initialUpscaler = readInt(storage == null ? null : new File(storage, "veil-upscaler-mode"), 0);
        if (initialUpscaler < 0 || initialUpscaler > 4) initialUpscaler = 0;
        int initialScale = readScalePercent(storage == null ? null : new File(storage, "veil-native-scaling"));
        final int[] current = {initialUpscaler, initialScale};
        final boolean[] needsRestart = {false};

        float density = activity.getResources().getDisplayMetrics().density;
        int pad = Math.round(16 * density);
        int gap = Math.round(8 * density);

        LinearLayout content = new LinearLayout(activity);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setPadding(pad, Math.round(8 * density), pad, Math.round(8 * density));

        TextView upscalerHeader = sectionHeader("Upscaler", 0);
        content.addView(upscalerHeader);

        Button[] upscalerButtons = new Button[UPSCALER_LABELS.length];
        for (int i = 0; i < UPSCALER_LABELS.length; ++i) {
            Button btn = new Button(activity);
            upscalerButtons[i] = btn;
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
            lp.topMargin = gap;
            content.addView(btn, lp);
        }

        TextView scaleHeader = sectionHeader("Render Scale", pad);
        content.addView(scaleHeader);

        Button[] scaleButtons = new Button[SCALE_LABELS.length];
        for (int i = 0; i < SCALE_LABELS.length; ++i) {
            Button btn = new Button(activity);
            scaleButtons[i] = btn;
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
            lp.topMargin = gap;
            content.addView(btn, lp);
        }

        TextView note = new TextView(activity);
        note.setTextColor(0xffc9c0ae);
        note.setTextSize(12);
        note.setGravity(Gravity.LEFT);
        LinearLayout.LayoutParams noteLp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        noteLp.topMargin = pad;
        content.addView(note, noteLp);

        Runnable refresh = () -> {
            for (int i = 0; i < UPSCALER_LABELS.length; ++i) {
                boolean selected = current[0] == UPSCALER_VALUES[i];
                upscalerButtons[i].setText((selected ? "* " : "") + UPSCALER_LABELS[i]);
                styleChoice(upscalerButtons[i], selected, density);
            }
            for (int i = 0; i < SCALE_LABELS.length; ++i) {
                boolean selected = current[1] == SCALE_VALUES[i];
                scaleButtons[i].setText((selected ? "* " : "") + SCALE_LABELS[i]);
                styleChoice(scaleButtons[i], selected, density);
            }
            if (needsRestart[0]) {
                note.setText("Saved. Close and reopen Open Amalur to apply render resolution / surface mode.");
            } else if (current[1] == 100) {
                note.setText("At 100% Native scale, pixels render 1:1 with no upscaler pass needed.");
            } else if (current[0] == 0) {
                note.setText("Android Hardware Scaling lets the display controller scale the buffer with minimal GPU cost.");
            } else if (current[0] == 1) {
                note.setText("SGSR v1 runs a single fast mobile edge-sharpening Vulkan pass.");
            } else if (current[0] == 3) {
                note.setText("SGSR v2 runs temporal upscaling with motion vectors and native HUD/UI when 3D scale is below 100%.");
            } else if (current[0] == 4) {
                note.setText("NPU runs QuickSRNet 2x neural super-resolution on the Qualcomm Hexagon HTP at 50% (960x540 -> 1920x1080) with native UI.");
            } else {
                note.setText("FSR 1.0 runs 2-pass EASU + RCAS edge reconstruction and sharpening.");
            }
        };

        for (int i = 0; i < UPSCALER_VALUES.length; ++i) {
            final int mode = UPSCALER_VALUES[i];
            upscalerButtons[i].setOnClickListener(v -> {
                if (storage == null) return;
                int previous = current[0];
                if (writeValue(new File(storage, "veil-upscaler-mode"), Integer.toString(mode))) {
                    current[0] = mode;
                    VeilActivity.setUpscalerMode(mode);
                    if ((previous == 0) != (mode == 0) && current[1] != 100) {
                        needsRestart[0] = true;
                    }
                    refresh.run();
                }
            });
        }

        for (int i = 0; i < SCALE_VALUES.length; ++i) {
            final int percent = SCALE_VALUES[i];
            scaleButtons[i].setOnClickListener(v -> {
                if (storage == null) return;
                if (writeValue(new File(storage, "veil-native-scaling"), Integer.toString(percent))) {
                    if (current[1] != percent) {
                        needsRestart[0] = true;
                    }
                    current[1] = percent;
                    refresh.run();
                }
            });
        }

        refresh.run();

        ScrollView scroll = new ScrollView(activity);
        scroll.addView(content);

        VeilDialogs.show(new AlertDialog.Builder(activity)
                .setTitle("Display Scaling")
                .setView(scroll)
                .setNegativeButton("Close game", (dialog, button) -> {
                    activity.finishAndRemoveTask();
                    Process.killProcess(Process.myPid());
                })
                .setPositiveButton("Done", null));
    }

    private TextView sectionHeader(String title, int topMargin) {
        TextView view = new TextView(activity);
        view.setText(title);
        view.setTextSize(14);
        view.setTextColor(0xffe5d3ad);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.topMargin = topMargin;
        view.setLayoutParams(lp);
        return view;
    }

    private static void styleChoice(Button button, boolean selected, float density) {
        VeilDialogs.styleButton(button);
        GradientDrawable background = new GradientDrawable();
        background.setColor(selected ? 0xff283636 : 0xff161d1d);
        background.setStroke(Math.max(1, Math.round((selected ? 2 : 1) * density)),
                selected ? 0xffe5c883 : 0xff6e6248);
        button.setBackground(background);
        button.setTextColor(selected ? 0xfff5e8c8 : 0xffcbc3b3);
    }

    private static int readScalePercent(File file) {
        int value = readInt(file, 100);
        if (value == 1) return 100;
        for (int preset : SCALE_VALUES) {
            if (preset == value) return preset;
        }
        return 100;
    }

    private static int readInt(File file, int fallback) {
        if (file == null || !file.isFile()) return fallback;
        try {
            String raw = new String(Files.readAllBytes(file.toPath()), StandardCharsets.UTF_8).trim();
            return Integer.parseInt(raw);
        } catch (IOException | NumberFormatException error) {
            return fallback;
        }
    }

    private static boolean writeValue(File target, String value) {
        File temp = new File(target.getParentFile(), "." + target.getName() + ".tmp");
        try {
            Files.write(temp.toPath(), (value + "\n").getBytes(StandardCharsets.UTF_8));
            Files.move(temp.toPath(), target.toPath(),
                    StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
            return true;
        } catch (IOException error) {
            temp.delete();
            return false;
        }
    }
}
