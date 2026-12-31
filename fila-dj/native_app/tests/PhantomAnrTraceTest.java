package org.filadj.studio;

import java.io.ByteArrayInputStream;
import java.io.InputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;

public final class PhantomAnrTraceTest {
    private static void require(boolean ok, String name) {
        if (!ok) throw new AssertionError(name);
    }
    private static String parse(String text, int pid) {
        return PhantomAnrTrace.read(new ByteArrayInputStream(text.getBytes(StandardCharsets.UTF_8)), pid);
    }
    private static final String HEAD = "----- pid 314 at 2026-12-31 15:00:00 -----\n";
    private static final String END = "----- end 314 -----\n";
    public static void main(String[] args) {
        String trace = HEAD +
            "Cmd line: org.filadj.studio\n" +
            "\"main\" prio=5 tid=1 Native\n" +
            "  native: #00 pc 0badbeef /private/music/BraDySecret/libc.so (__futex_wait+19)\n" +
            "  native: #01 pc 012345 /mnt/secret/libQt6Core_arm64-v8a.so (secret_symbol+3)\n" +
            "  at android.os.MessageQueue.nativePollOnce(Native method)\n" +
            "  at com.unsafe.Secret.token(Secret.java:12)\n" +
            "\"private-person\" prio=7\n" +
            "  at android.os.BinderProxy.transactNative(Native method)\n" +
            "\"RenderThread\" prio=7\n" +
            "  native: #00 pc 1234 /private/libQt6Quick_arm64-v8a.so (anything)\n" + END;
        String summary = parse(trace, 314);
        require(summary.contains("main: libc.so futex wait"), "native evidence");
        require(summary.contains("main: Qt Core"), "Qt module evidence");
        require(summary.contains("main: MessageQueue.nativePollOnce"), "Java evidence");
        require(summary.contains("RenderThread: Qt Quick"), "render thread");
        for (String denied : new String[]{"/private", "BraDySecret", "0badbeef", "secret_symbol",
                "0x1234", "012345", "private-person", "BinderProxy", "com.unsafe", "Secret.java", "2026-12", "314"})
            require(!summary.contains(denied), "privacy: " + denied);
        require(parse(trace, 315).equals(PhantomAnrTrace.UNAVAILABLE), "wrong pid");
        require(parse(trace.substring(0, trace.length() - END.length()), 314).equals(PhantomAnrTrace.UNAVAILABLE), "truncated");
        require(parse("random text", 314).equals(PhantomAnrTrace.UNAVAILABLE), "corrupt");
        require(PhantomAnrTrace.read(null, 314).equals(PhantomAnrTrace.UNAVAILABLE), "null");
        byte[] tooLarge = new byte[PhantomAnrTrace.MAX_BYTES + 1];
        require(PhantomAnrTrace.read(new ByteArrayInputStream(tooLarge), 314).equals(PhantomAnrTrace.UNAVAILABLE), "oversize");
        require(PhantomAnrTrace.read(new ByteArrayInputStream(new byte[]{(byte) 0xff}), 314).equals(PhantomAnrTrace.UNAVAILABLE), "malformed UTF-8");
        boolean[] closed = {false};
        InputStream ioError = new InputStream() {
            public int read() throws IOException { throw new IOException("/private/secret"); }
            public void close() { closed[0] = true; }
        };
        require(PhantomAnrTrace.read(ioError, 314).equals(PhantomAnrTrace.UNAVAILABLE) && closed[0], "I/O failure closed");
        String other = "----- pid 315 at date -----\n\"main\" prio=5\n  at android.os.BinderProxy.transactNative(Native method)\n----- end 315 -----\n";
        require(!parse(other + trace, 314).contains("BinderProxy"), "other process ignored");
        System.out.println("PHANTOM ANR trace privacy and bounds tests passed");
    }
}
