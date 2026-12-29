// SPDX-License-Identifier: Apache-2.0
// Included inside the anonymous namespace of GlobalShortcutManager.cpp.
// The offscreen tip68 driver opts in explicitly. Never reserve a desktop shortcut.
bool useIsolatedHotkeyBackend()
{
    return qEnvironmentVariableIntValue("WANMUSIC_TEST_HOTKEYS") == 1
        && qEnvironmentVariableIntValue("WANMUSIC_TEST_HOME") == 1
        && QStandardPaths::isTestModeEnabled()
        && QGuiApplication::platformName() == QStringLiteral("offscreen");
}

class IsolatedHotkeyBackend final : public GlobalShortcutBackend
{
public:
    using GlobalShortcutBackend::GlobalShortcutBackend;
    bool available() const override { return true; }
    void unregisterAll() override { m_bindings.clear(); }
    bool registerShortcut(const QString &id, const QKeySequence &sequence) override
    {
        if (sequence.isEmpty() || m_bindings.contains(sequence) || sequence[0].key() == Qt::Key_F12)
            return false;
#ifdef Q_OS_MACOS
        if (!MacHotkeyBackend::nativeKeyCode(sequence[0].key()).has_value())
            return false;
#endif
        m_bindings.insert(sequence, id);
        // Simulate a single key event through the real daemon dispatch path.
        if (!m_sent && sequence == QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_A)) {
            m_sent = true;
            QTimer::singleShot(0, this, [this, sequence] {
                if (m_bindings.contains(sequence))
                    emit shortcutTriggered(m_bindings.value(sequence));
            });
        }
        return true;
    }
private:
    bool m_sent = false;
    QHash<QKeySequence, QString> m_bindings;
};
