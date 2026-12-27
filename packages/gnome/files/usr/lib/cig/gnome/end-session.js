        // cig (packages/gnome, prepare): the answer Alpine's version leaves out
        const [cigClient] = cigReply.deepUnpack();
        Gio.DBus.session.signal_subscribe('org.gnome.SessionManager', 'org.gnome.SessionManager.ClientPrivate', null,
            cigClient, null, Gio.DBusSignalFlags.NONE, (c, sender, path, iface, signal) => {
                if (signal === 'QueryEndSession' || signal === 'EndSession') {
                    c.call('org.gnome.SessionManager', path, iface, 'EndSessionResponse',
                        GLib.Variant.new('(bs)', [true, '']), null, Gio.DBusCallFlags.NONE, -1, null, null);
                }
            });
