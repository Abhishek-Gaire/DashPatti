package com.dashpatti.game;

import android.Manifest;
import android.app.Activity;
import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothServerSocket;
import android.bluetooth.BluetoothSocket;
import android.content.pm.PackageManager;
import android.os.Build;

import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.UUID;

/**
 * #35: Bluetooth Classic (RFCOMM) helper for the native client.
 *
 * Raylib has no Bluetooth API. This class owns the sockets on the Java side and
 * calls back into C++ with the exact same length-prefixed JSON frames used by
 * TCP, so GameRoom sees Bluetooth peers exactly like any other Transport.
 * Every callback carries a small connection id; C++ maps it to a PeerId.
 */
public final class BtHelper {
    private static final String NAME = "DashPatti";
    // Fixed service UUID: any phone running this app can find the host.
    private static final UUID SERVICE = UUID.fromString("8cacdd5c-de61-48ac-ba20-f20bd979bd4a");

    private static BluetoothAdapter adapter() {
        return BluetoothAdapter.getDefaultAdapter();
    }

    public static native void onBtConnected(int id);
    public static native void onBtBytes(int id, byte[] data);
    public static native void onBtDisconnected(int id);

    /** True when Bluetooth can be offered; on Android 12+ check whether the adapter exists before permission. */
    public static boolean available(Activity context) {
        BluetoothAdapter a = adapter();
        if (a == null) return false;
        if (Build.VERSION.SDK_INT >= 31 &&
                context.checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT)
                        != PackageManager.PERMISSION_GRANTED)
            return true; // isEnabled() itself requires BLUETOOTH_CONNECT on Android 12+
        return a.isEnabled();
    }

    /** "Name|address" strings for the Join screen (paired/bonded devices). */
    public static String[] pairedDevices(Activity context) {
        List<String> out = new ArrayList<>();
        BluetoothAdapter a = adapter();
        if (a == null) return new String[0];
        if (Build.VERSION.SDK_INT >= 31 &&
                context.checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT)
                        != PackageManager.PERMISSION_GRANTED)
            return new String[0];
        Set<BluetoothDevice> set = a.getBondedDevices();
        for (BluetoothDevice d : set) {
            String name = d.getName();
            out.add((name == null || name.isEmpty() ? d.getAddress() : name) + "|" + d.getAddress());
        }
        return out.toArray(new String[0]);
    }

    /** True when every runtime permission Bluetooth needs on this API level is granted. */
    public static boolean hasPermissions(Activity context) {
        if (Build.VERSION.SDK_INT >= 31) {
            return context.checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT)
                            == PackageManager.PERMISSION_GRANTED
                    && context.checkSelfPermission(Manifest.permission.BLUETOOTH_SCAN)
                            == PackageManager.PERMISSION_GRANTED
                    && context.checkSelfPermission(Manifest.permission.BLUETOOTH_ADVERTISE)
                            == PackageManager.PERMISSION_GRANTED;
        }
        return context.checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION)
                == PackageManager.PERMISSION_GRANTED;
    }

    /** Ask for Bluetooth permissions when Join or Bluetooth hosting is first used. */
    public static void requestPermissions(Activity context) {
        List<String> needed = new ArrayList<>();
        if (Build.VERSION.SDK_INT >= 31) {
            if (context.checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT)
                    != PackageManager.PERMISSION_GRANTED)
                needed.add(Manifest.permission.BLUETOOTH_CONNECT);
            if (context.checkSelfPermission(Manifest.permission.BLUETOOTH_SCAN)
                    != PackageManager.PERMISSION_GRANTED)
                needed.add(Manifest.permission.BLUETOOTH_SCAN);
            if (context.checkSelfPermission(Manifest.permission.BLUETOOTH_ADVERTISE)
                    != PackageManager.PERMISSION_GRANTED)
                needed.add(Manifest.permission.BLUETOOTH_ADVERTISE);
        } else if (context.checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION)
                != PackageManager.PERMISSION_GRANTED) {
            needed.add(Manifest.permission.ACCESS_FINE_LOCATION);
        }
        if (!needed.isEmpty())
            context.requestPermissions(needed.toArray(new String[0]), 35);
    }

    private static int nextId = 1;
    private static BluetoothServerSocket serverSocket;
    private static final Map<Integer, BluetoothSocket> sockets = new HashMap<>();
    private static Thread acceptThread;

    /** Start listening for RFCOMM clients; each accepted socket gets its own id. */
    public static synchronized boolean startServer() {
        BluetoothAdapter a = adapter();
        if (a == null || !a.isEnabled()) return false;
        try {
            serverSocket = a.listenUsingRfcommWithServiceRecord(NAME, SERVICE);
        } catch (IOException | SecurityException e) {
            return false;
        }
        acceptThread = new Thread(() -> {
            while (serverSocket != null) {
                final BluetoothSocket socket;
                try {
                    socket = serverSocket.accept();
                } catch (IOException | SecurityException e) {
                    break;
                }
                final int id;
                synchronized (BtHelper.class) {
                    id = nextId++;
                    sockets.put(id, socket);
                }
                onBtConnected(id);
                new Thread(() -> readLoop(socket, id), "dashpatti-bt-read").start();
            }
        }, "dashpatti-bt-accept");
        acceptThread.start();
        return true;
    }

    /** Connect to a paired/bonded host by Bluetooth address. */
    public static synchronized boolean connect(String address) {
        BluetoothAdapter a = adapter();
        if (a == null || !a.isEnabled()) return false;
        try {
            BluetoothDevice device = a.getRemoteDevice(address);
            BluetoothSocket socket = device.createRfcommSocketToServiceRecord(SERVICE);
            a.cancelDiscovery();
            socket.connect();
            final int id;
            synchronized (BtHelper.class) {
                id = nextId++;
                sockets.put(id, socket);
            }
            onBtConnected(id);
            new Thread(() -> readLoop(socket, id), "dashpatti-bt-read").start();
            return true;
        } catch (IOException | SecurityException | IllegalArgumentException e) {
            return false;
        }
    }

    /** Write framed bytes to one connection. */
    public static synchronized boolean send(int id, byte[] data) {
        BluetoothSocket socket = sockets.get(id);
        if (socket == null) return false;
        try {
            OutputStream out = socket.getOutputStream();
            out.write(data);
            out.flush();
            return true;
        } catch (IOException e) {
            return false;
        }
    }

    /** Close every socket and stop accepting. Safe to call repeatedly. */
    public static synchronized void stop() {
        try {
            if (serverSocket != null) serverSocket.close();
        } catch (IOException ignored) { }
        serverSocket = null;
        for (BluetoothSocket s : sockets.values()) {
            try { s.close(); } catch (IOException ignored) { }
        }
        sockets.clear();
        if (acceptThread != null) acceptThread.interrupt();
        acceptThread = null;
    }

    private static void readLoop(BluetoothSocket socket, int id) {
        try {
            InputStream in = socket.getInputStream();
            byte[] buf = new byte[4096];
            int n;
            while ((n = in.read(buf)) > 0) {
                byte[] chunk = new byte[n];
                System.arraycopy(buf, 0, chunk, 0, n);
                onBtBytes(id, chunk);
            }
        } catch (IOException ignored) { }
        finally {
            synchronized (BtHelper.class) { sockets.remove(id); }
            try { socket.close(); } catch (IOException ignored) { }
            onBtDisconnected(id);
        }
    }
}
