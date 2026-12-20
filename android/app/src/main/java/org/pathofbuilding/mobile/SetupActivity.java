package org.pathofbuilding.mobile;

import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageInfo;
import android.graphics.Color;
import android.os.Bundle;
import android.view.Gravity;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;

import java.io.BufferedOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/**
 * Unpacks Path of Building's Lua code and data from the APK the first time the app runs
 * (and after each update), then starts the game activity.
 */
public class SetupActivity extends Activity {
    private TextView status;
    private ProgressBar bar;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        File dataDir = new File(getFilesDir(), "pob");
        File stamp = new File(dataDir, ".unpacked");
        String want = versionStamp();
        if (want.equals(readFile(stamp))) {
            launch();
            return;
        }

        LinearLayout layout = new LinearLayout(this);
        layout.setOrientation(LinearLayout.VERTICAL);
        layout.setGravity(Gravity.CENTER);
        layout.setBackgroundColor(Color.BLACK);
        layout.setPadding(80, 80, 80, 80);
        TextView title = new TextView(this);
        title.setText("Path of Building");
        title.setTextColor(0xFFE8C66A);
        title.setTextSize(28);
        title.setGravity(Gravity.CENTER);
        status = new TextView(this);
        status.setText("Preparing game data...");
        status.setTextColor(Color.LTGRAY);
        status.setGravity(Gravity.CENTER);
        status.setPadding(0, 30, 0, 30);
        bar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        bar.setMax(1000);
        layout.addView(title);
        layout.addView(status);
        layout.addView(bar, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));
        setContentView(layout);

        new Thread(() -> {
            try {
                unpack(dataDir);
                writeFile(stamp, want);
                runOnUiThread(this::launch);
            } catch (Exception e) {
                runOnUiThread(() -> status.setText("Could not unpack the game data:\n" + e));
            }
        }).start();
    }

    private void launch() {
        startActivity(new Intent(this, PoBActivity.class));
        finish();
    }

    private String versionStamp() {
        try {
            PackageInfo pi = getPackageManager().getPackageInfo(getPackageName(), 0);
            return pi.versionName + "/" + pi.lastUpdateTime;
        } catch (Exception e) {
            return "unknown";
        }
    }

    private void unpack(File dataDir) throws IOException {
        deleteRecursive(dataDir);
        if (!dataDir.mkdirs() && !dataDir.isDirectory()) {
            throw new IOException("cannot create " + dataDir);
        }
        long total = 60L << 20;
        try {
            total = getAssets().openFd("pob-data.zip").getLength();
        } catch (IOException ignored) {
            // compressed asset: keep the estimate
        }
        long done = 0;
        byte[] buf = new byte[1 << 16];
        String root = dataDir.getCanonicalPath() + File.separator;
        try (InputStream raw = getAssets().open("pob-data.zip");
             ZipInputStream zip = new ZipInputStream(raw)) {
            ZipEntry e;
            int files = 0;
            while ((e = zip.getNextEntry()) != null) {
                File out = new File(dataDir, e.getName());
                if (!out.getCanonicalPath().startsWith(root)) {
                    throw new IOException("bad entry " + e.getName());
                }
                if (e.isDirectory()) {
                    out.mkdirs();
                    continue;
                }
                File parent = out.getParentFile();
                if (parent != null) parent.mkdirs();
                try (OutputStream os = new BufferedOutputStream(new FileOutputStream(out))) {
                    int n;
                    while ((n = zip.read(buf)) > 0) {
                        os.write(buf, 0, n);
                    }
                }
                done += Math.max(0, e.getCompressedSize());
                files++;
                final int progress = (int) Math.min(1000, done * 1000 / Math.max(1, total));
                final int count = files;
                if (files % 20 == 0) {
                    runOnUiThread(() -> {
                        bar.setProgress(progress);
                        status.setText("Preparing game data... (" + count + " files)");
                    });
                }
            }
        }
    }

    private static void deleteRecursive(File f) {
        File[] children = f.listFiles();
        if (children != null) {
            for (File c : children) deleteRecursive(c);
        }
        f.delete();
    }

    private static String readFile(File f) {
        try (InputStream in = new FileInputStream(f)) {
            byte[] b = new byte[(int) f.length()];
            int n = in.read(b);
            return new String(b, 0, Math.max(0, n), StandardCharsets.UTF_8);
        } catch (IOException e) {
            return "";
        }
    }

    private static void writeFile(File f, String s) throws IOException {
        try (OutputStream os = new FileOutputStream(f)) {
            os.write(s.getBytes(StandardCharsets.UTF_8));
        }
    }
}
