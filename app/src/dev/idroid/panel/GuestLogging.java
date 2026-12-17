// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

/**
 * Verbose guest logging, chosen in Settings' developer diagnostics instead of typing
 * {@code --log} into files/mac/ikernel.args over adb. The names are ikernel's own categories;
 * the basic set says which processes load, what is missing and which paths are used, enough to
 * tell a hung daemon from a crash, while the detailed set costs a much larger log (hundreds of
 * megabytes on a busy boot) and stays a second switch.
 *
 * Nothing here touches Android, so the arguments are checked as a unit test.
 */
final class GuestLogging {
    static final String PREFS = "guest-logging";
    static final String KEY_VERBOSE = "verbose";
    static final String KEY_DETAILED = "detailed";

    private static final String[] BASIC = {"load", "missing", "path"};
    private static final String[] DETAILED = {"vm", "trap", "enter", "caller", "frames"};

    private GuestLogging() { }

    /**
     * What Settings adds to the command, empty when the logging is off or when ikernel.args
     * already names --log: ikernel ORs the mask of every --log it is given, so adding beside
     * the person's file would widen their narrower choice rather than honour it. The joined
     * --log= spelling is a guard too, though kernel/main.cpp reads the separate "--log
     * CATEGORY" form only and ignores it, so standing aside keeps the file authoritative.
     */
    static java.util.List<String> arguments(boolean verbose, boolean detailed,
                                            java.util.List<String> extra) {
        if (!verbose || hasLogOption(extra)) return java.util.Collections.emptyList();
        java.util.ArrayList<String> categories = new java.util.ArrayList<>();
        for (String name : BASIC) categories.add(name);
        if (detailed) for (String name : DETAILED) categories.add(name);
        java.util.List<String> args = new java.util.ArrayList<>();
        args.add("--log");
        args.add(String.join(",", categories));
        return args;
    }

    private static boolean hasLogOption(java.util.List<String> extra) {
        if (extra == null) return false;
        for (String arg : extra)
            if ("--log".equals(arg) || arg.startsWith("--log=")) return true;
        return false;
    }
}