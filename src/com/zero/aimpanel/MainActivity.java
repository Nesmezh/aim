package com.zero.aimpanel;

import android.app.Activity;
import android.content.res.AssetManager;
import android.graphics.Typeface;
import android.os.Bundle;
import android.util.Log;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;

public class MainActivity extends Activity {
    static final String TAG = "zeroaim";
    static final String PKG = "com.axlebolt.standoff2";
    TextView logInner;

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        ScrollView sv = new ScrollView(this);
        LinearLayout l = new LinearLayout(this);
        l.setOrientation(LinearLayout.VERTICAL);

        Button btn = new Button(this);
        btn.setText("INJECT");

        btn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                new Thread(new Runnable() {
                    @Override
                    public void run() {
                        inject();
                    }
                }).start();
            }
        });

        logInner = new TextView(this);
        logInner.setTextSize(11);
        logInner.setTypeface(Typeface.MONOSPACE);

        l.addView(btn, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        l.addView(logInner);
        sv.addView(l);
        setContentView(sv);
    }

    void say(final String s) {
        Log.i(TAG, s);
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                logInner.append(s + "\n");
            }
        });
    }

    File extract(String name) throws Exception {
        File f = new File(getFilesDir(), name);
        if (f.exists()) f.delete();
        AssetManager am = getAssets();
        try (InputStream in = am.open(name);
             OutputStream out = new FileOutputStream(f)) {
            byte[] buf = new byte[65536];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
        }
        f.setExecutable(true, false);
        return f;
    }

    String sh(String cmd) {
        try {
            Process p = Runtime.getRuntime().exec(new String[]{"su", "-c", cmd});
            BufferedReader r = new BufferedReader(
                    new InputStreamReader(p.getInputStream()));
            StringBuilder sb = new StringBuilder();
            String line;
            while ((line = r.readLine()) != null) sb.append(line).append('\n');
            p.waitFor();
            return sb.toString();
        } catch (Exception e) {
            return "ERR " + e;
        }
    }

    void inject() {
        try {
            say("--- zeroaim ---");
            say("su: " + sh("id").trim());

            // pidof может вернуть несколько PID через пробел (zygote + game).
            // ps fallback тоже может отдать несколько строк. Берём первый числовой.
            String line = sh("pidof " + PKG).trim();
            if (line.isEmpty()) {
                line = sh("ps -A | grep " + PKG + " | awk '{print $2}'").trim();
            }
            String pid = "";
            for (String tok : line.split("\\s+")) {
                if (tok.matches("\\d+")) { pid = tok; break; }
            }
            if (pid.isEmpty()) {
                say("game not running");
                return;
            }
            say("pid=" + pid);

            File inj = extract("injector");
            File lib = extract("libaimbot.so");
            say("extracted: " + inj.getName() + ", " + lib.getName());

            sh("chmod 755 " + inj.getAbsolutePath());
            String out = sh(inj.getAbsolutePath() + " " + pid + " "
                          + lib.getAbsolutePath() + " 2>&1");
            say("inject: " + out.trim());
        } catch (Throwable t) {
            say("fail: " + t);
        }
    }
}
