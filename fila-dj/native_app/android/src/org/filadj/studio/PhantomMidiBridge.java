package org.filadj.studio;

import android.app.Activity;
import android.content.Context;
import android.media.midi.MidiDevice;
import android.media.midi.MidiDeviceInfo;
import android.media.midi.MidiInputPort;
import android.media.midi.MidiManager;
import android.media.midi.MidiOutputPort;
import android.media.midi.MidiReceiver;
import android.os.Handler;
import android.os.HandlerThread;
import org.json.JSONArray;
import org.json.JSONObject;

import java.io.Closeable;
import java.io.IOException;
import java.util.ArrayDeque;

/**
 * Android MIDI 1.0 byte-stream transport. Android names ports relative to the
 * device: a device output is an application input, and vice versa. All opens
 * are asynchronous; the snapshot reports connected only once a real port opens.
 */
public final class PhantomMidiBridge {
    private static final Object LOCK = new Object();
    private static final Object QUEUE_LOCK = new Object();
    private static final int MAX_QUEUE = 2048;
    private static final ArrayDeque<Integer> incoming = new ArrayDeque<>(MAX_QUEUE);
    private static MidiManager manager;
    private static HandlerThread thread;
    private static Handler handler;
    private static MidiDevice inputDevice, outputDevice;
    private static MidiOutputPort input;
    private static MidiInputPort output;
    private static int inputPortId = -1, outputPortId = -1;
    private static boolean inputOpening, outputOpening;
    private static volatile int inputGeneration;
    private static int outputGeneration;
    private static String inputName = "", outputName = "", inputError = "", outputError = "";
    private static long received, dropped;

    private PhantomMidiBridge() {}

    private static final MidiManager.DeviceCallback deviceCallback = new MidiManager.DeviceCallback() {
        @Override public void onDeviceRemoved(MidiDeviceInfo info) {
            synchronized (LOCK) {
                if (inputPortId >= 0 && (inputPortId >>> 8) == info.getId()) {
                    closeInputLocked();
                    inputError = "MIDI input disconnected.";
                }
                if (outputPortId >= 0 && (outputPortId >>> 8) == info.getId()) {
                    closeOutputLocked();
                    outputError = "MIDI output disconnected.";
                }
            }
        }
    };

    public static boolean initialize() {
        synchronized (LOCK) {
            if (manager != null) return true;
            Activity activity = PhantomActivity.activity();
            if (activity == null) return false;
            MidiManager service = (MidiManager) activity.getApplicationContext().getSystemService(Context.MIDI_SERVICE);
            if (service == null) return false;
            try {
                thread = new HandlerThread("PhantomMidi");
                thread.start();
                handler = new Handler(thread.getLooper());
                service.registerDeviceCallback(deviceCallback,handler);
                manager = service;
                return true;
            } catch (RuntimeException e) {
                if (thread != null) thread.quitSafely();
                thread = null;
                handler = null;
                return false;
            }
        }
    }

    private static int key(MidiDeviceInfo info, int port) {
        // MIDI service ids and port indexes are bounded for one device listing.
        if (info.getId() < 0 || info.getId() > 0x7fffff || port < 0 || port > 255) return -1;
        return (info.getId() << 8) | port;
    }

    private static String name(MidiDeviceInfo info, MidiDeviceInfo.PortInfo port) {
        String device = info.getProperties().getString(MidiDeviceInfo.PROPERTY_NAME);
        if (device == null || device.isEmpty()) device = info.getProperties().getString(MidiDeviceInfo.PROPERTY_PRODUCT);
        if (device == null || device.isEmpty()) device = "MIDI device " + info.getId();
        String n = port.getName();
        return device + " · " + ((n == null || n.isEmpty()) ? "Port " + (port.getPortNumber()+1) : n);
    }

    private static final class PortRef {
        final MidiDeviceInfo device;
        final MidiDeviceInfo.PortInfo port;
        PortRef(MidiDeviceInfo d, MidiDeviceInfo.PortInfo p) { device=d; port=p; }
    }

    private static PortRef findLocked(int id, int type) {
        if (manager == null || id < 0) return null;
        for (MidiDeviceInfo device : manager.getDevices()) {
            for (MidiDeviceInfo.PortInfo port : device.getPorts()) {
                if (port.getType() == type && key(device,port.getPortNumber()) == id)
                    return new PortRef(device,port);
            }
        }
        return null;
    }

    public static String snapshot() {
        initialize();
        synchronized (LOCK) {
            try {
                JSONArray ins = new JSONArray(), outs = new JSONArray();
                if (manager != null) {
                    for (MidiDeviceInfo d : manager.getDevices()) {
                        for (MidiDeviceInfo.PortInfo p : d.getPorts()) {
                            int id = key(d,p.getPortNumber());
                            if (id < 0) continue;
                            boolean receives = p.getType() == MidiDeviceInfo.PortInfo.TYPE_OUTPUT;
                            boolean sends = p.getType() == MidiDeviceInfo.PortInfo.TYPE_INPUT;
                            if (!receives && !sends) continue;
                            JSONObject item = new JSONObject()
                                .put("id",id).put("name",name(d,p))
                                .put("connected",receives ? input != null && inputPortId == id : output != null && outputPortId == id);
                            if (receives) ins.put(item); else outs.put(item);
                        }
                    }
                }
                long rx, loss;
                synchronized (QUEUE_LOCK) { rx = received; loss = dropped; }
                return new JSONObject().put("available",manager != null)
                    .put("inputs",ins).put("outputs",outs)
                    .put("inputConnected",input != null).put("outputConnected",output != null)
                    .put("inputOpening",inputOpening).put("outputOpening",outputOpening)
                    .put("inputName",inputName).put("outputName",outputName)
                    .put("inputError",inputError).put("outputError",outputError)
                    .put("receivedPackets",rx)
                    .put("droppedPackets",loss).toString();
            } catch (Exception e) {
                return "{\"available\":false,\"inputs\":[],\"outputs\":[],\"inputConnected\":false,\"outputConnected\":false,\"inputError\":\"MIDI enumeration failed.\"}";
            }
        }
    }

    public static boolean openInput(final int id) {
        if (!initialize()) return false;
        synchronized (LOCK) {
            try {
                final PortRef ref = findLocked(id,MidiDeviceInfo.PortInfo.TYPE_OUTPUT);
                if (ref == null) { inputError="MIDI input is no longer available."; return false; }
                closeInputLocked();
                final int generation = inputGeneration;
                inputPortId=id;
                inputOpening=true;
                inputError="";
                inputName=name(ref.device,ref.port);
                manager.openDevice(ref.device,device -> {
                    synchronized (LOCK) {
                        if (generation != inputGeneration) { closeQuietly(device); return; }
                        inputOpening=false;
                        if (device == null) { closeInputLocked(); inputError="Android denied or could not open MIDI input."; return; }
                        try {
                            MidiOutputPort port=device.openOutputPort(ref.port.getPortNumber());
                            if (port == null) { closeQuietly(device); closeInputLocked(); inputError="Could not open MIDI input port."; return; }
                            inputDevice=device;
                            input=port;
                            port.connect(new Parser(generation));
                        } catch (RuntimeException e) {
                            closeQuietly(device);
                            closeInputLocked();
                            inputError="MIDI input connection failed.";
                        }
                    }
                },handler);
                return true;
            } catch (RuntimeException e) {
                closeInputLocked();
                inputError="MIDI input permission or connection failed.";
                return false;
            }
        }
    }

    public static boolean openOutput(final int id) {
        if (!initialize()) return false;
        synchronized (LOCK) {
            try {
                final PortRef ref = findLocked(id,MidiDeviceInfo.PortInfo.TYPE_INPUT);
                if (ref == null) { outputError="MIDI output is no longer available."; return false; }
                closeOutputLocked();
                final int generation = outputGeneration;
                outputPortId=id;
                outputOpening=true;
                outputError="";
                outputName=name(ref.device,ref.port);
                manager.openDevice(ref.device,device -> {
                    synchronized (LOCK) {
                        if (generation != outputGeneration) { closeQuietly(device); return; }
                        outputOpening=false;
                        if (device == null) { closeOutputLocked(); outputError="Android denied or could not open MIDI output."; return; }
                        try {
                            MidiInputPort port=device.openInputPort(ref.port.getPortNumber());
                            if (port == null) { closeQuietly(device); closeOutputLocked(); outputError="MIDI output port is busy or unavailable."; return; }
                            outputDevice=device;
                            output=port;
                        } catch (RuntimeException e) {
                            closeQuietly(device);
                            closeOutputLocked();
                            outputError="MIDI output connection failed.";
                        }
                    }
                },handler);
                return true;
            } catch (RuntimeException e) {
                closeOutputLocked();
                outputError="MIDI output permission or connection failed.";
                return false;
            }
        }
    }

    /** Parse MIDI channel voice bytes, preserving fragmented and running-status messages. */
    static final class Parser extends MidiReceiver {
        private final int generation;
        private int running, needed, got, d1;
        private boolean sysex;
        Parser(int generation) { this.generation=generation; }

        @Override public void onSend(byte[] data,int offset,int count,long timestamp) {
            synchronized (QUEUE_LOCK) {
                if (generation != inputGeneration) return;
                int end=Math.min(data.length,offset+count);
                for (int i=Math.max(0,offset); i<end; ++i) {
                    int b=data[i]&0xff;
                    // Real-time bytes can appear anywhere and must not cancel
                    // running status or corrupt fragmented channel messages.
                    if (b >= 0xf8) continue;
                    if (b >= 0x80) {
                        if (b >= 0xf0) {
                            sysex=b==0xf0;
                            running=needed=got=0;
                            continue;
                        }
                        sysex=false;
                        running=b;
                        int hi=b&0xf0;
                        needed=(hi==0xc0 || hi==0xd0) ? 1 : 2;
                        got=0;
                        continue;
                    }
                    if (sysex || running==0 || needed==0) continue;
                    if (got==0) d1=b;
                    if (++got == needed) {
                        int packed=running | (d1<<8) | ((needed==1 ? 0 : b)<<16);
                        ++received;
                        if (incoming.size()>=MAX_QUEUE) { incoming.removeFirst(); ++dropped; }
                        incoming.addLast(packed);
                        got=0;
                    }
                }
            }
        }
    }

    public static int[] drainInput() {
        synchronized (QUEUE_LOCK) {
            // Bound bridge work per Qt timer tick even when the device floods.
            int[] packets=new int[Math.min(incoming.size(),256)];
            for (int i=0;i<packets.length;++i) packets[i]=incoming.removeFirst();
            return packets;
        }
    }

    public static boolean sendShort(int status,int data1,int data2) {
        synchronized (LOCK) {
            if (output == null || status < 0x80 || status >= 0xf0) return false;
            final int hi=status&0xf0;
            byte[] bytes=(hi==0xc0 || hi==0xd0)
                ? new byte[]{(byte)status,(byte)(data1&0x7f)}
                : new byte[]{(byte)status,(byte)(data1&0x7f),(byte)(data2&0x7f)};
            try {
                output.send(bytes,0,bytes.length);
                return true;
            } catch (IOException | RuntimeException e) {
                closeOutputLocked();
                outputError="MIDI output disconnected or unavailable.";
                return false;
            }
        }
    }

    private static void closeQuietly(Closeable obj) {
        if (obj != null) try { obj.close(); } catch (IOException | RuntimeException ignored) {}
    }
    private static void closeInputLocked() {
        ++inputGeneration;
        closeQuietly(input); input=null;
        closeQuietly(inputDevice); inputDevice=null;
        inputPortId=-1; inputName=""; inputOpening=false;
        synchronized (QUEUE_LOCK) { incoming.clear(); received=0; dropped=0; }
    }
    private static void closeOutputLocked() {
        ++outputGeneration;
        closeQuietly(output); output=null;
        closeQuietly(outputDevice); outputDevice=null;
        outputPortId=-1; outputName=""; outputOpening=false;
    }
    public static void closePorts() {
        synchronized (LOCK) {
            closeInputLocked(); closeOutputLocked();
            inputError=outputError="";
        }
    }
    public static void shutdown() {
        synchronized (LOCK) {
            closePorts();
            if (manager != null) try { manager.unregisterDeviceCallback(deviceCallback); } catch (RuntimeException ignored) {}
            manager=null;
            if (thread != null) thread.quitSafely();
            thread=null; handler=null;
        }
    }
}
