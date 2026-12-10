package org.kogger.koggerapp;

import android.content.Context;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.os.ParcelFileDescriptor;

/** Bind only bridge sockets; leave internet/map downloads on the default network. */
public final class BridgeWifi {
    public static boolean bind(int fd) {
        Context context = KoggerActivity.getInstance();
        if (context == null) return false;
        ConnectivityManager cm = (ConnectivityManager)
                context.getSystemService(Context.CONNECTIVITY_SERVICE);
        if (cm == null) return false;
        try {
            for (Network network : cm.getAllNetworks()) {
                NetworkCapabilities caps = cm.getNetworkCapabilities(network);
                if (caps != null && caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI)) {
                    // fromFd duplicates the descriptor; closing it preserves Qt's socket.
                    try (ParcelFileDescriptor duplicate = ParcelFileDescriptor.fromFd(fd)) {
                        network.bindSocket(duplicate.getFileDescriptor());
                        return true;
                    }
                }
            }
        } catch (Exception error) {
            android.util.Log.w("BridgeWifi", "Cannot bind bridge socket to Wi-Fi", error);
        }
        return false;
    }
    private BridgeWifi() {}
}
