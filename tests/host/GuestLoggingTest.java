// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.util.Arrays;
import java.util.Collections;
import java.util.List;

/** Regression tests for the --log arguments Settings adds to a boot. */
public final class GuestLoggingTest {
    private static void check(boolean cond, String msg) {
        if (!cond) throw new AssertionError(msg);
    }

    private static List<String> list(String... items) {
        return Arrays.asList(items);
    }

    public static void main(String[] args) {
        // 1. Off: nothing is added, whatever ikernel.args holds.
        check(GuestLogging.arguments(false, false, Collections.emptyList()).isEmpty(), "off adds nothing");
        check(GuestLogging.arguments(false, true, list("--only", "Safari")).isEmpty(),
                "detailed without verbose adds nothing");

        // 2. The basic set, in one --log so ikernel parses it as one mask.
        List<String> basic = GuestLogging.arguments(true, false, Collections.emptyList());
        check(basic.size() == 2, "the basic set is two arguments: " + basic);
        check("--log".equals(basic.get(0)), "first argument is --log");
        check("load,missing,path".equals(basic.get(1)), "basic categories: " + basic.get(1));

        // 3. The detailed set on top of the basic one, in the order ikernel names them.
        List<String> all = GuestLogging.arguments(true, true, Collections.emptyList());
        check(all.size() == 2, "the detailed set is still two arguments: " + all);
        check("load,missing,path,vm,trap,enter,caller,frames".equals(all.get(1)),
                "all categories: " + all.get(1));

        // 4. ikernel.args naming --log stands on its own: neither spelling is added beside it.
        //    kernel/main.cpp reads the separate "--log CATEGORY" form only, so the "--log="
        //    check says the app stays out of it, not that such a boot logs anything.
        check(GuestLogging.arguments(true, false, list("--log", "missing")).isEmpty(),
                "a separate --log in ikernel.args wins");
        check(GuestLogging.arguments(true, true, list("--log=trap,vm")).isEmpty(),
                "--log= in ikernel.args wins");
        check(GuestLogging.arguments(true, false, list("--log-file", "/data/x")).size() == 2,
                "an option merely starting with --log does not stand in for --log");

        // 5. A null list (safe mode's empty extra, or nothing read) does not throw.
        check(GuestLogging.arguments(true, false, null).size() == 2, "a null extra is fine");
        check(GuestLogging.arguments(true, false, Collections.emptyList())
                .equals(GuestLogging.arguments(true, false, Collections.emptyList())),
                "the same choice gives the same arguments");

        System.out.println("ok");
    }
}