package org.pathofbuilding.mobile;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.util.List;
import java.util.Map;

/** Called from native code (http.cpp) to make web requests for Path of Building. */
public final class NativeBridge {
    private NativeBridge() {}

    /**
     * Opens a web page. The Path of Exile account sign-in page opens inside the app (LoginActivity),
     * everything else in the phone's browser.
     */
    public static boolean openUrl(android.app.Activity activity, String url) {
        try {
            android.net.Uri uri = android.net.Uri.parse(url);
            android.content.Intent intent;
            if ("www.pathofexile.com".equals(uri.getHost()) && "/oauth/authorize".equals(uri.getPath())
                    && uri.getQueryParameter("redirect_uri") != null) {
                intent = new android.content.Intent(activity, LoginActivity.class);
                intent.putExtra(LoginActivity.EXTRA_URL, url);
            } else {
                intent = new android.content.Intent(android.content.Intent.ACTION_VIEW, uri);
            }
            activity.startActivity(intent);
            return true;
        } catch (Exception e) {
            return false;
        }
    }

    /**
     * @return { Integer status, String headers, byte[] body, String redirectUrl, String error }
     */
    public static Object[] httpRequest(String url, String method, String[] headers, byte[] body,
                                       boolean follow, String userAgent, int timeoutSec) {
        String current = url;
        try {
            for (int hop = 0; hop < 10; hop++) {
                HttpURLConnection c = (HttpURLConnection) new URL(current).openConnection();
                c.setInstanceFollowRedirects(false);
                c.setConnectTimeout(Math.max(5, Math.min(timeoutSec, 30)) * 1000);
                c.setReadTimeout(Math.max(5, timeoutSec) * 1000);
                c.setRequestMethod(method);
                c.setRequestProperty("User-Agent", userAgent != null && !userAgent.isEmpty()
                        ? userAgent : "Path of Building Mobile");
                if (headers != null) {
                    for (String h : headers) {
                        int colon = h.indexOf(':');
                        if (colon > 0) {
                            c.setRequestProperty(h.substring(0, colon).trim(), h.substring(colon + 1).trim());
                        }
                    }
                }
                if (body != null) {
                    c.setDoOutput(true);
                    c.setFixedLengthStreamingMode(body.length);
                    try (OutputStream os = c.getOutputStream()) {
                        os.write(body);
                    }
                }
                int code = c.getResponseCode();
                String location = c.getHeaderField("Location");
                if (code >= 300 && code < 400 && location != null) {
                    String next = new URL(new URL(current), location).toString();
                    if (follow) {
                        c.disconnect();
                        current = next;
                        if (code == 303) { method = "GET"; body = null; }
                        continue;
                    }
                    return new Object[] { code, headerText(c, code), new byte[0], next, null };
                }
                InputStream in = null;
                try {
                    in = c.getInputStream();
                } catch (IOException e) {
                    in = c.getErrorStream();
                }
                byte[] data = in != null ? readAll(in) : new byte[0];
                String hdr = headerText(c, code);
                c.disconnect();
                return new Object[] { code, hdr, data, null, null };
            }
            return new Object[] { 0, "", new byte[0], null, "Too many redirects" };
        } catch (Exception e) {
            return new Object[] { 0, "", new byte[0], null, e.toString() };
        }
    }

    private static String headerText(HttpURLConnection c, int code) {
        StringBuilder sb = new StringBuilder();
        sb.append("HTTP/1.1 ").append(code).append("\r\n");
        for (Map.Entry<String, List<String>> e : c.getHeaderFields().entrySet()) {
            if (e.getKey() == null) continue;
            for (String v : e.getValue()) {
                sb.append(e.getKey()).append(": ").append(v).append("\r\n");
            }
        }
        sb.append("\r\n");
        return sb.toString();
    }

    private static byte[] readAll(InputStream in) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        byte[] buf = new byte[1 << 15];
        int n;
        while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
        in.close();
        return out.toByteArray();
    }
}
