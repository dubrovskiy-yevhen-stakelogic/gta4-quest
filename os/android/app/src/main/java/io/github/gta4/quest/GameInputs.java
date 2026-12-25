package io.github.gta4.quest;

import java.io.*;
import java.net.URL;
import java.security.MessageDigest;
import java.util.Locale;
import java.util.function.IntConsumer;
import javax.net.ssl.HttpsURLConnection;

/** Same byte checks for user documents, local builds and the Hub download. */
final class GameInputs {
    static final String LOCAL = "gta4_local/TU8";
    static final String REMOTE = "gta4_update.url";
    static final long[] SIZE = {7835492352L, 3715072L};
    static final String[] LABEL = {"USA disc image (.iso)", "Title Update 8 (0.0.8.5)"};
    private static final String[] HASH = {
        "9b44b402dae25079766427ae8d5a810f7853c15b916fd8e43f860917d8e35b86",
        "b5d5ae820a7461db10048e44d6723fd4e4566b042932bedf60db2855bee95be4"
    };

    static InputStream download(String address) throws IOException {
        URL url = new URL(address);
        if (!"https".equals(url.getProtocol()) || url.getUserInfo() != null || url.getHost().isEmpty())
            throw new IOException("Invalid update server.");
        HttpsURLConnection c = (HttpsURLConnection) url.openConnection();
        c.setInstanceFollowRedirects(false);
        c.setConnectTimeout(15000);
        c.setReadTimeout(30000);
        c.setRequestProperty("Accept-Encoding", "identity");
        try {
            if (c.getResponseCode() != 200 ||
                    (c.getContentLengthLong() >= 0 && c.getContentLengthLong() != SIZE[1]))
                throw new IOException("Update unavailable. Select TU8 manually.");
            return new FilterInputStream(c.getInputStream()) {
                @Override public void close() throws IOException {
                    try { super.close(); } finally { c.disconnect(); }
                }
            };
        } catch (IOException e) {
            c.disconnect();
            throw e;
        }
    }

    /** Checks size and SHA-256 while copying. A null out only checks. */
    static void verify(int slot, InputStream in, OutputStream out, IntConsumer progress) throws Exception {
        if (in == null) throw new IOException("Cannot open this file.");
        MessageDigest sha = MessageDigest.getInstance("SHA-256");
        byte[] buffer = new byte[1024 * 1024];
        long count = 0;
        int last = -1;
        for (int n; (n = in.read(buffer)) != -1;) {
            count += n;
            if (count > SIZE[slot]) throw new IOException("The selected file is too large.");
            sha.update(buffer, 0, n);
            if (out != null) out.write(buffer, 0, n);
            int pct = (int) (count * 100 / SIZE[slot]);
            if (pct != last) progress.accept(pct);
            last = pct;
        }
        StringBuilder hex = new StringBuilder();
        for (byte b : sha.digest()) hex.append(String.format(Locale.ROOT, "%02x", b & 255));
        if (count != SIZE[slot] || !HASH[slot].contentEquals(hex))
            throw new IOException("Unsupported file. Select " + LABEL[slot] + ".");
    }
}
