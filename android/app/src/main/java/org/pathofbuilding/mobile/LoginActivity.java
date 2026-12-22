package org.pathofbuilding.mobile;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Color;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.webkit.CookieManager;
import android.webkit.WebResourceRequest;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;

/**
 * Shows the Path of Exile account sign-in page inside the app. After signing in, the site redirects to
 * PoB's local server (LaunchServer.lua) on http://localhost, which receives the code; then this closes.
 * Staying inside the app keeps PoB in the foreground, so Android does not pause it during sign-in.
 */
public class LoginActivity extends Activity {
    public static final String EXTRA_URL = "url";

    private WebView web;
    private ProgressBar progress;
    private String authUrl;
    private String redirectUri;
    private boolean done;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        authUrl = getIntent().getStringExtra(EXTRA_URL);
        if (authUrl == null) {
            finish();
            return;
        }
        redirectUri = Uri.parse(authUrl).getQueryParameter("redirect_uri");

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(Color.BLACK);

        LinearLayout bar = new LinearLayout(this);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setPadding(dp(8), dp(4), dp(8), dp(4));
        bar.setBackgroundColor(Color.rgb(24, 24, 24));

        Button cancel = new Button(this);
        cancel.setText("Cancel");
        cancel.setOnClickListener(v -> cancel());
        bar.addView(cancel);

        TextView title = new TextView(this);
        title.setText("Sign in to Path of Exile");
        title.setTextColor(Color.rgb(230, 200, 140));
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16);
        title.setPadding(dp(12), 0, dp(12), 0);
        bar.addView(title, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));

        Button browser = new Button(this);
        browser.setText("Use browser");
        browser.setOnClickListener(v -> openInBrowser());
        bar.addView(browser);

        root.addView(bar, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        progress = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        progress.setMax(100);
        root.addView(progress, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(3)));

        web = new WebView(this);
        WebSettings s = web.getSettings();
        s.setJavaScriptEnabled(true);
        s.setDomStorageEnabled(true);
        s.setLoadWithOverviewMode(true);
        s.setUseWideViewPort(true);
        CookieManager.getInstance().setAcceptCookie(true);
        CookieManager.getInstance().setAcceptThirdPartyCookies(web, true);
        web.setWebViewClient(new WebViewClient() {
            @Override
            public boolean shouldOverrideUrlLoading(WebView view, WebResourceRequest request) {
                String scheme = request.getUrl().getScheme();
                if ("http".equals(scheme) || "https".equals(scheme)) {
                    return false;
                }
                // Links to other apps (for example a store or mail app)
                try {
                    startActivity(new Intent(Intent.ACTION_VIEW, request.getUrl()));
                } catch (Exception ignored) {
                }
                return true;
            }

            @Override
            public void onPageStarted(WebView view, String url, android.graphics.Bitmap favicon) {
                progress.setVisibility(View.VISIBLE);
            }

            @Override
            public void onPageFinished(WebView view, String url) {
                progress.setVisibility(View.GONE);
                if (isRedirect(url)) {
                    // PoB's server has answered; give the person a moment to read it, then go back
                    done = true;
                    CookieManager.getInstance().flush();
                    new Handler(Looper.getMainLooper()).postDelayed(LoginActivity.this::finish, 1200);
                }
            }
        });
        web.setWebChromeClient(new android.webkit.WebChromeClient() {
            @Override
            public void onProgressChanged(WebView view, int newProgress) {
                progress.setProgress(newProgress);
            }
        });
        root.addView(web, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1));
        setContentView(root);

        if (savedInstanceState != null) {
            web.restoreState(savedInstanceState);
        } else {
            web.loadUrl(authUrl);
        }
    }

    private boolean isRedirect(String url) {
        return url != null && redirectUri != null && url.startsWith(redirectUri);
    }

    private int dp(int v) {
        return Math.round(v * getResources().getDisplayMetrics().density);
    }

    @Override
    protected void onSaveInstanceState(Bundle out) {
        super.onSaveInstanceState(out);
        if (web != null) {
            web.saveState(out);
        }
    }

    @Override
    public void onBackPressed() {
        if (web != null && web.canGoBack() && !done) {
            web.goBack();
        } else {
            cancel();
        }
    }

    /** Tells PoB's waiting server that sign-in was cancelled, so it stops waiting. */
    private void cancel() {
        if (!done && redirectUri != null) {
            done = true;
            final String url = redirectUri + "/?error=access_denied&error_description=Sign-in%20cancelled";
            new Thread(() -> {
                try {
                    java.net.HttpURLConnection c =
                            (java.net.HttpURLConnection) new java.net.URL(url).openConnection();
                    c.setConnectTimeout(3000);
                    c.setReadTimeout(3000);
                    c.getResponseCode();
                    c.disconnect();
                } catch (Exception ignored) {
                }
            }).start();
        }
        finish();
    }

    /** Falls back to the phone's browser; PoB's server keeps waiting for the redirect. */
    private void openInBrowser() {
        try {
            startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(authUrl)));
            done = true;
            finish();
        } catch (Exception ignored) {
        }
    }

    @Override
    protected void onDestroy() {
        if (web != null) {
            web.destroy();
        }
        super.onDestroy();
    }
}
