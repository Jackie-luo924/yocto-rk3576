/*
 * 连接页：输入设备地址 / token / 分辨率 / 码率 / 帧率 / 显示模式，建立会话。
 */
package com.rk.remote.client;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.os.Bundle;
import android.text.InputType;
import android.view.View;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

public final class ConnectActivity extends Activity {

    static final String PREFS = "rkremote";
    static final String KEY_HOST = "host";
    static final String KEY_TOKEN = "token";
    static final String KEY_DISPLAY = "display";
    static final String KEY_BITRATE = "bitrate";
    static final String KEY_FPS = "fps";
    static final String KEY_VIRTUAL = "virtual";
    static final String KEY_VOLUME_KEYS = "volume_keys";

    private static final String DEFAULT_HOST = "192.168.0.70";
    private static final String DEFAULT_TOKEN = "rk3576";
    private static final String DEFAULT_DISPLAY = "1280x720";
    private static final String DEFAULT_BITRATE = "4000000";
    private static final String DEFAULT_FPS = "30";

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        SharedPreferences prefs = getSharedPreferences(PREFS, Context.MODE_PRIVATE);

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(24), dp(48), dp(24), dp(24));

        TextView title = new TextView(this);
        title.setText("RK Remote 控制端");
        title.setTextSize(20f);
        root.addView(title, matchWrap());

        final EditText host = field(prefs.getString(KEY_HOST, DEFAULT_HOST),
                "设备地址，如 192.168.0.70", InputType.TYPE_CLASS_TEXT);
        root.addView(host, matchWrap());

        final EditText token = field(prefs.getString(KEY_TOKEN, DEFAULT_TOKEN),
                "访问 token（默认 rk3576）", InputType.TYPE_CLASS_TEXT);
        root.addView(token, matchWrap());

        final EditText display = field(prefs.getString(KEY_DISPLAY, DEFAULT_DISPLAY),
                "分辨率，如 1280x720", InputType.TYPE_CLASS_TEXT);
        root.addView(display, matchWrap());

        final EditText bitrate = field(prefs.getString(KEY_BITRATE, DEFAULT_BITRATE),
                "码率 bps（默认 4000000）", InputType.TYPE_CLASS_NUMBER);
        root.addView(bitrate, matchWrap());

        final EditText fps = field(prefs.getString(KEY_FPS, DEFAULT_FPS),
                "帧率上限（默认 30）", InputType.TYPE_CLASS_NUMBER);
        root.addView(fps, matchWrap());

        final CheckBox virtual = new CheckBox(this);
        virtual.setText("直接使用虚拟屏（镜像受限时勾选）");
        virtual.setChecked(prefs.getBoolean(KEY_VIRTUAL, false));
        root.addView(virtual, matchWrap());

        final CheckBox volumeKeys = new CheckBox(this);
        volumeKeys.setText("音量键控制远端（EAVB 音量）");
        volumeKeys.setChecked(prefs.getBoolean(KEY_VOLUME_KEYS, true));
        root.addView(volumeKeys, matchWrap());

        Button connect = new Button(this);
        connect.setText("连接");
        connect.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                String h = host.getText().toString().trim();
                if (h.isEmpty()) {
                    return;
                }
                String t = token.getText().toString().trim();
                String d = display.getText().toString().trim();
                if (d.isEmpty()) {
                    d = DEFAULT_DISPLAY;
                }
                int b = parseOrDefault(bitrate.getText().toString(), 4_000_000);
                int f = parseOrDefault(fps.getText().toString(), 30);
                boolean vd = virtual.isChecked();
                boolean vk = volumeKeys.isChecked();

                prefs.edit().putString(KEY_HOST, h).putString(KEY_TOKEN, t)
                        .putString(KEY_DISPLAY, d)
                        .putString(KEY_BITRATE, String.valueOf(b))
                        .putString(KEY_FPS, String.valueOf(f))
                        .putBoolean(KEY_VIRTUAL, vd)
                        .putBoolean(KEY_VOLUME_KEYS, vk)
                        .apply();

                Intent intent = new Intent(ConnectActivity.this, RemoteActivity.class);
                intent.putExtra(RemoteActivity.EXTRA_HOST, h);
                intent.putExtra(RemoteActivity.EXTRA_TOKEN, t);
                intent.putExtra(RemoteActivity.EXTRA_DISPLAY, d);
                intent.putExtra(RemoteActivity.EXTRA_BITRATE, b);
                intent.putExtra(RemoteActivity.EXTRA_FPS, f);
                intent.putExtra(RemoteActivity.EXTRA_VIRTUAL, vd);
                intent.putExtra(RemoteActivity.EXTRA_VOLUME_KEYS, vk);
                startActivity(intent);
            }
        });
        root.addView(connect, matchWrap());

        // 小屏手机上字段较多，允许滚动
        ScrollView scroll = new ScrollView(this);
        scroll.addView(root);
        setContentView(scroll);
    }

    private EditText field(String value, String hint, int inputType) {
        EditText edit = new EditText(this);
        edit.setHint(hint);
        edit.setInputType(inputType);
        edit.setText(value);
        return edit;
    }

    private static int parseOrDefault(String text, int def) {
        try {
            return Integer.parseInt(text.trim());
        } catch (NumberFormatException e) {
            return def;
        }
    }

    private LinearLayout.LayoutParams matchWrap() {
        return new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT);
    }

    private int dp(int value) {
        return (int) (value * getResources().getDisplayMetrics().density);
    }
}
