package org.filadj.studio;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.charset.CodingErrorAction;
import java.nio.charset.StandardCharsets;
import java.util.LinkedHashSet;
import java.util.Set;
import java.util.concurrent.TimeUnit;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** Local, allowlisted ANR evidence. No raw lines, addresses, names or paths leave this helper. */
final class PhantomAnrTrace {
    static final int MAX_BYTES = 256 * 1024;
    static final String UNAVAILABLE = "Local ANR trace: unavailable or outside diagnostic limits.";
    private static final Pattern START = Pattern.compile("^----- pid ([0-9]{1,10}) at .+ -----$");
    private static final Pattern END = Pattern.compile("^----- end ([0-9]{1,10}) -----$");
    private static final Pattern THREAD = Pattern.compile("^\\\"(main|qtMainLoopThread|QtThread|RenderThread|PhantomAudioOutput)\\\"(?: |$).*");
    private static final Pattern ANY_THREAD = Pattern.compile("^\\\"[^\\\"]*\\\"(?: |$).*");
    // Match only actual stack-frame prefixes. Never echo the matched text. The
    // entire output vocabulary below is fixed, including module/symbol labels.
    private static final Pattern NATIVE = Pattern.compile("^\\s*native: #[0-9]+ pc [0-9a-fA-F]+ ([^\\s]+)(?: \\(([^)]*)\\))?.*$");
    private static final Pattern JAVA = Pattern.compile("^\\s*at ([A-Za-z0-9_.$]+)\\(.*$");

    static String read(InputStream source, int pid) {
        if (source == null) return UNAVAILABLE;
        // Always close even on invalid identity, over-limit or malformed input.
        try (InputStream stream = source) {
            if (pid <= 0) return UNAVAILABLE;
            long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(1);
            ByteArrayOutputStream bytes = new ByteArrayOutputStream(8192);
            byte[] buffer = new byte[4096];
            for (;;) {
                if (System.nanoTime() - deadline >= 0) return UNAVAILABLE;
                int n = stream.read(buffer, 0, Math.min(buffer.length, MAX_BYTES + 1 - bytes.size()));
                if (n < 0) break;
                if (n == 0 || bytes.size() + n > MAX_BYTES) return UNAVAILABLE;
                bytes.write(buffer, 0, n);
            }
            if (System.nanoTime() - deadline >= 0) return UNAVAILABLE;
            String text = StandardCharsets.UTF_8.newDecoder()
                .onMalformedInput(CodingErrorAction.REPORT)
                .onUnmappableCharacter(CodingErrorAction.REPORT)
                .decode(ByteBuffer.wrap(bytes.toByteArray())).toString();
            return parse(text, pid);
        } catch (IOException | RuntimeException ignored) {
            return UNAVAILABLE;
        }
    }

    private static String parse(String text, int pid) {
        final String wanted = Integer.toString(pid);
        boolean active = false, complete = false;
        String thread = "";
        Set<String> observations = new LinkedHashSet<>();
        for (String line : text.split("\\r?\\n")) {
            // Limit pathological lines and never match or retain their contents.
            if (line.length() > 2048) { thread = ""; continue; }
            Matcher start = START.matcher(line);
            if (start.matches()) {
                active = wanted.equals(start.group(1));
                thread = "";
                continue;
            }
            Matcher end = END.matcher(line);
            if (end.matches()) {
                if (active && wanted.equals(end.group(1))) { complete = true; break; }
                active = false; thread = ""; continue;
            }
            if (!active) continue;
            Matcher header = THREAD.matcher(line);
            if (header.matches()) {
                thread = header.group(1);
                observations.add(thread + ": present");
                continue;
            }
            if (ANY_THREAD.matcher(line).matches()) { thread = ""; continue; }
            if (thread.isEmpty()) continue;
            String evidence = evidence(line);
            if (!evidence.isEmpty() && observations.size() < 32)
                observations.add(thread + ": " + evidence);
        }
        if (!complete || observations.isEmpty()) return UNAVAILABLE;
        return "Local ANR trace (allowlisted frames; not a root-cause verdict):\n"
            + String.join("\n", observations);
    }

    private static String evidence(String line) {
        Matcher javaFrame = JAVA.matcher(line);
        if (javaFrame.matches()) {
            switch (javaFrame.group(1)) {
                case "android.os.MessageQueue.nativePollOnce": return "MessageQueue.nativePollOnce";
                case "android.os.Looper.loop": return "Looper.loop";
                case "android.os.Looper.loopOnce": return "Looper.loopOnce";
                case "android.os.BinderProxy.transactNative": return "BinderProxy.transactNative";
                case "android.os.BinderProxy.transact": return "BinderProxy.transact";
                case "java.lang.Object.wait": return "Object.wait";
                case "java.lang.Thread.join": return "Thread.join";
                case "org.qtproject.qt.android.QtNative.runPendingCppRunnables": return "QtNative.runPendingCppRunnables";
                default: return "";
            }
        }
        Matcher nativeFrame = NATIVE.matcher(line);
        if (!nativeFrame.matches()) return "";
        String module = nativeFrame.group(1);
        module = module.substring(module.lastIndexOf('/') + 1);
        String symbol = nativeFrame.group(2);
        if (symbol == null) symbol = "";
        switch (module) {
            case "libc.so":
                if (symbol.startsWith("__futex_wait")) return "libc.so futex wait";
                if (symbol.startsWith("pthread_mutex_lock")) return "libc.so mutex lock";
                if (symbol.startsWith("fsync") || symbol.startsWith("fdatasync")) return "libc.so filesystem sync";
                if (symbol.startsWith("read") || symbol.startsWith("__read")) return "libc.so read";
                return "libc.so";
            case "libbinder.so": return "libbinder.so";
            case "libbinder_ndk.so": return "libbinder_ndk.so";
            case "libutils.so": return "libutils.so";
            case "libandroid_runtime.so": return "libandroid_runtime.so";
            case "libart.so": return "libart.so";
            case "libQt6Core_arm64-v8a.so": case "libQt6Core.so": return "Qt Core";
            case "libQt6Gui_arm64-v8a.so": case "libQt6Gui.so": return "Qt Gui";
            case "libQt6Quick_arm64-v8a.so": case "libQt6Quick.so": return "Qt Quick";
            case "libQt6Multimedia_arm64-v8a.so": case "libQt6Multimedia.so": return "Qt Multimedia";
            case "libdjfila_studio_arm64-v8a.so": case "libPHANTOM_arm64-v8a.so": return "PHANTOM native";
            default: return "";
        }
    }
}
