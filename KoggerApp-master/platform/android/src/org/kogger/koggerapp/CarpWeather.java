package org.kogger.koggerapp;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import javax.net.ssl.HttpsURLConnection;

/** Called on a worker thread. Use Android's HTTPS stack on the default network.
 * The autopilot and sonar sockets are separately bound to the boat's Wi-Fi. */
public final class CarpWeather {
    private CarpWeather() {}
    public static String fetch(String endpoint) {
        HttpsURLConnection connection = null;
        try {
            URL url = new URL(endpoint);
            if (!"https".equals(url.getProtocol()) || !"api.open-meteo.com".equals(url.getHost())
                    || !"/v1/forecast".equals(url.getPath())) return "";
            connection = (HttpsURLConnection) url.openConnection();
            connection.setInstanceFollowRedirects(false);
            connection.setConnectTimeout(7000);
            connection.setReadTimeout(10000);
            connection.setUseCaches(false);
            if (connection.getResponseCode() != 200) return "";
            try (InputStream input = connection.getInputStream();
                 ByteArrayOutputStream body = new ByteArrayOutputStream()) {
                byte[] buffer = new byte[4096];
                for (int n; (n = input.read(buffer)) != -1;) {
                    if (body.size() + n > 131072) return "";
                    body.write(buffer, 0, n);
                }
                return new String(body.toByteArray(), StandardCharsets.UTF_8);
            }
        } catch (IOException | SecurityException ex) {
            return "";
        } finally {
            if (connection != null) connection.disconnect();
        }
    }
}
