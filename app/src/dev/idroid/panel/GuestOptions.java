// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.ArrayList;
import java.util.List;

/**
 * The arguments ikernel is told at the next start: files/ikernel.args, one argument per line,
 * which Kernel.lines reads it as. Settings' developer diagnostics types them here instead of
 * over adb, so a diagnostic needs no cable and the file reaches Share logs as it is.
 *
 * Nothing here touches Android, so the text and its file are checked as a unit test.
 */
final class GuestOptions {
    private GuestOptions() { }

    /** The field's lines as arguments: trimmed, and the blanks dropped, as Kernel reads them. */
    static List<String> arguments(String text) {
        List<String> args = new ArrayList<>();
        if (text == null) return args;
        for (String line : text.split("\n")) {
            String trimmed = line.trim();
            if (!trimmed.isEmpty()) args.add(trimmed);
        }
        return args;
    }

    /** The field's text for arguments, one per line. */
    static String text(List<String> args) {
        StringBuilder text = new StringBuilder();
        if (args != null)
            for (String arg : args) {
                if (text.length() > 0) text.append('\n');
                text.append(arg);
            }
        return text.toString();
    }

    /**
     * Writes the file, one argument per line, replaced whole so a boot cannot read half of it.
     * Nothing left removes it: the file is absent normally, and safe mode reads none of it.
     */
    /**
     * What ikernel accepts, one flag per line as it is typed: taken from kernel/main.cpp's
     * usage() and its option loop so the reference beside the field cannot drift from what the
     * binary parses. The boot's own --root is given by the app, so it is not typed here.
     */
    static final String OPTIONS =
            "--log trap,missing,load,vm,path,enter,caller,frames\n"
          + "-e KEY=VALUE            one more variable of the guest's environment\n"
          + "--guest-env KEY=VALUE   a variable for the guest only (at most 16 of these)\n"
          + "--system-env KEY=VALUE  a variable for the whole system\n"
          + "--only PROGRAM          log and trace one guest program\n"
          + "--pid N                 the guest's first process (launchd unless named)\n"
          + "--probe-after N         arm the trap watch at the guest's Nth trap\n"
          + "--probe ADDR[:HITS[:REG[:OFF]]]  watch an address\n"
          + "--poke ADDR=VALUE       write an address\n"
          + "--scratch DIR           a separate arena beside a booted system\n"
          + "--sileo                 load the jailbreak's own daemons\n"
          + "--tweaks                the daemons tweaks names (needs --sileo too)\n"
          + "--no-qos-nice           leave threads at their own priority\n"
          + "--pacga-trap            do not answer with the compatibility stubs\n"
          + "--avc-decoder --hevc-decoder  use the host's video decoder\n"
          + "--gpu SOCKET | --gpu-record FILE   the rendering host\n"
          + "--gpu-only PROGRAM | --gpu-not PROGRAM   which programs it renders\n"
          + "--panel WxH[@PPI]       the panel window   --phone-display WxH@SCALE the phone's\n"
          + "--refresh HZ            the panel's rate (10..240)   --touch-rotate DEG (0/90/180/270)\n"
          + "--serial SERIAL         the device's serial the guest reports\n"
          + "--panel-socket PATH --audio-socket PATH --battery-socket PATH\n"
          + "--torch-socket PATH --wifi-socket PATH --panel-port N   links to the host\n";

    static void save(File file, String text) throws IOException {
        List<String> args = arguments(text);
        if (args.isEmpty()) {
            Files.deleteIfExists(file.toPath());
            return;
        }
        File parent = file.getParentFile();
        if (parent != null && !parent.isDirectory() && !parent.mkdirs())
            throw new IOException("cannot create " + parent);
        File fresh = new File(file.getPath() + ".new");
        StringBuilder body = new StringBuilder();
        for (String arg : args) {
            body.append(arg).append('\n');
        }
        try {
            Files.write(fresh.toPath(), body.toString().getBytes(StandardCharsets.UTF_8));
            // Replacing rather than writing in place, so a boot reads the whole file or none of it.
            Files.move(fresh.toPath(), file.toPath(), StandardCopyOption.REPLACE_EXISTING);
        } catch (IOException e) {
            fresh.delete();
            throw new IOException("cannot write " + file.getName());
        }
    }
}
