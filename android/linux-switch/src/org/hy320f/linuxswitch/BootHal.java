package org.hy320f.linuxswitch;

import java.lang.reflect.Method;

/**
 * Talks to Android's boot HAL (HIDL android.hardware.boot@1.2) over HwBinder.
 * This Android has no {@code bootctl} program, so this is its stand-in.
 *
 * <p>HwBinder is a hidden platform API, which an app may not call. Run this
 * class in its own runtime instead, where that check does not apply:
 * {@code app_process -Djava.class.path=<apk> /system/bin
 * org.hy320f.linuxswitch.BootHal <command>}. Commands:
 *
 * <ul>
 *   <li>{@code status}: slot count, current slot, active slot, and per slot
 *       whether it is bootable and marked successful (reads only)
 *   <li>{@code set-active <slot>}: make that slot the next start
 * </ul>
 *
 * <p>Prints one line per value; exit code 0 on success.
 */
public final class BootHal {
    private static final String V1_0 = "android.hardware.boot@1.0::IBootControl";
    private static final String V1_2 = "android.hardware.boot@1.2::IBootControl";

    // Method numbers, in the order the .hal files declare them.
    private static final int GET_NUMBER_SLOTS = 1;
    private static final int GET_CURRENT_SLOT = 2;
    private static final int SET_ACTIVE_BOOT_SLOT = 4;
    private static final int IS_SLOT_BOOTABLE = 6;
    private static final int IS_SLOT_MARKED_SUCCESSFUL = 7;
    private static final int GET_ACTIVE_BOOT_SLOT = 11;

    private final Object binder;

    private BootHal() throws Exception {
        Class<?> hwBinder = Class.forName("android.os.HwBinder");
        binder = hwBinder.getMethod("getService", String.class, String.class)
                .invoke(null, V1_2, "default");
    }

    public static void main(String[] args) {
        try {
            BootHal hal = new BootHal();
            String command = args.length > 0 ? args[0] : "status";
            if (command.equals("status")) {
                int slots = hal.call(V1_0, GET_NUMBER_SLOTS, -1).readInt32();
                System.out.println("slots " + slots);
                System.out.println("current " + hal.call(V1_0, GET_CURRENT_SLOT, -1).readInt32());
                System.out.println("active " + hal.call(V1_2, GET_ACTIVE_BOOT_SLOT, -1).readInt32());
                for (int slot = 0; slot < slots; slot++) {
                    // BoolResult: 1 true, 0 false, -1 invalid slot.
                    System.out.println("slot " + slot
                            + " bootable " + hal.call(V1_0, IS_SLOT_BOOTABLE, slot).readInt32()
                            + " successful "
                            + hal.call(V1_0, IS_SLOT_MARKED_SUCCESSFUL, slot).readInt32());
                }
                System.exit(0);
            } else if (command.equals("set-active") && args.length == 2) {
                int slot = Integer.parseInt(args[1]);
                // CommandResult {bool success; string errMsg}: a 24-byte buffer.
                Reply reply = hal.call(V1_0, SET_ACTIVE_BOOT_SLOT, slot);
                boolean ok = reply.readCommandSuccess();
                int active = hal.call(V1_2, GET_ACTIVE_BOOT_SLOT, -1).readInt32();
                System.out.println("set-active " + (ok ? "ok" : "failed") + ", active " + active);
                System.exit(ok && active == slot ? 0 : 1);
            } else {
                System.err.println("usage: BootHal status | set-active <slot>");
                System.exit(2);
            }
        } catch (Throwable error) {
            Throwable cause = error.getCause() != null ? error.getCause() : error;
            System.err.println("boot HAL: " + cause);
            System.exit(1);
        }
    }

    /** Sends one call; {@code arg} is the slot, or -1 for none. */
    private Reply call(String iface, int code, int arg) throws Exception {
        Class<?> parcelClass = Class.forName("android.os.HwParcel");
        Object request = parcelClass.getConstructor().newInstance();
        parcelClass.getMethod("writeInterfaceToken", String.class).invoke(request, iface);
        if (arg >= 0) {
            parcelClass.getMethod("writeInt32", int.class).invoke(request, arg);
        }
        Object reply = parcelClass.getConstructor().newInstance();
        Class<?> iHwBinder = Class.forName("android.os.IHwBinder");
        iHwBinder.getMethod("transact", int.class, parcelClass, parcelClass, int.class)
                .invoke(binder, code, request, reply, 0);
        parcelClass.getMethod("verifySuccess").invoke(reply);
        parcelClass.getMethod("releaseTemporaryStorage").invoke(request);
        return new Reply(parcelClass, reply);
    }

    /** A call's answer. */
    private static final class Reply {
        private final Class<?> type;
        private final Object parcel;

        Reply(Class<?> type, Object parcel) {
            this.type = type;
            this.parcel = parcel;
        }

        int readInt32() throws Exception {
            return (Integer) type.getMethod("readInt32").invoke(parcel);
        }

        boolean readCommandSuccess() throws Exception {
            Object blob = type.getMethod("readBuffer", long.class).invoke(parcel, 24L);
            Method getBool = blob.getClass().getMethod("getBool", long.class);
            return (Boolean) getBool.invoke(blob, 0L);
        }
    }
}
