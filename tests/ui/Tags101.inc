// SPDX-License-Identifier: Apache-2.0
// Download post-processing. Only the isolated runner's synthetic media is used.
void runTags101Checks()
{
    qInfo() << "[tags101] driver start";
    auto check = [](const QString &name, bool ok) {
        qInfo().noquote() << "[tags101] CHECK" << name << "=" << (ok ? "ok" : "FAIL");
        return ok;
    };
    const QString home = qEnvironmentVariable("WANMUSIC_DATA_DIR");
    const auto dir = home + "/downloads";
    const auto tone = qEnvironmentVariable("WANMUSIC_PQ7_FIXTURE");
    if (!check("isolated", qEnvironmentVariable("WANMUSIC_TEST_HOME") == "1" && !home.isEmpty()
               && QFileInfo(tone).isFile() && QDir().mkpath(dir) && DownloadFiles::records().isEmpty()))
        return;

    auto read = [](const QString &path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    };
    auto write = [](const QString &path, const QByteArray &data) {
        QFile file(path);
        return file.open(QIODevice::WriteOnly | QIODevice::NewOnly) && file.write(data) == data.size();
    };
    QImage image(32, 32, QImage::Format_RGB32);
    image.fill(Qt::cyan);
    QBuffer png;
    png.open(QIODevice::WriteOnly);
    image.save(&png, "PNG");
    const QVariantMap defaults{
        {"title", "甲"}, {"artist", "乙"}, {"album", ""}, {"hash", "offline-1"},
        {"duration", 60}, {"source", 0}, {"quality", 2}, {"type", "wav"},
        {"downloadAutoImport", true}, {"coverData", png.data()},
        {"lyrics", QVariantList{QVariantMap{{"time", 123}, {"text", "Test"}},
                                QVariantMap{{"time", 19530}, {"text", "End"}}}},
        {"translate", QVariantList{"测试", QVariantMap{{"text", "结束"}}}}
    };
    auto publish = [&](const QString &path, const QVariantMap &options, const QString &fixture) {
        const auto stage = path + ".temp." + QFileInfo(path).suffix();
        if (!check("stage", QFile::copy(fixture, stage)))
            return QStringLiteral("copy failed");
        auto warning = DownloadFiles::prepare(stage, path, options);
        const auto stem = path.left(path.lastIndexOf('.'));
        if (!check("unpublished", !QFile::exists(path) && !DownloadFiles::records().contains(path)
                    && !QFile::exists(stem + ".jpg") && !QFile::exists(stem + ".lrc")
                    && QFile::rename(stage, path)))
            return QStringLiteral("publish failed");
        warning += DownloadFiles::record(path, options);
        if (!warning.isEmpty())
            qInfo().noquote() << "[tags101]" << warning;
        return warning;
    };

    const auto seeded = home + "/fixture.wav";
    if (!check("seed", QFile::copy(tone, seeded) && LocalMedia::writeMetadata(seeded,
                   {{"title", "原始"}, {"album", "专辑"}, {"year", 2020}, {"track", 9}, {"genre", "测试"}})))
        return;
    const auto source = read(seeded);
    const auto embedded = dir + "/embedded.wav";
    check("embedded", publish(embedded, defaults, seeded).isEmpty()
           && !QFile::exists(dir + "/embedded.json") && !QFile::exists(dir + "/embedded.lrc")
           && !QFile::exists(dir + "/embedded.jpg") && read(embedded).contains(png.data()));
    const auto tags = LocalMedia::readAudioInfo(embedded);
    check("patch", tags.value("title") == "甲" && tags.value("artist") == "乙"
          && tags.value("album") == "专辑" && tags.value("year") == 2020 && tags.value("track") == 9
          && tags.value("genre") == "测试" && source == read(seeded));
    const auto words = LocalLyricsReader::read(embedded);
    check("timing", words.value("source").toString().startsWith("embedded")
          && words.value("lyrics").toList().value(1).toMap().value("time") == 19530
          && words.value("translate").toList().value(0) == "测试"
          && words.value("translate").toList().value(1) == "结束");

    auto settings = defaults;
    settings.insert("downloadEmbed", false);
    settings.insert("downloadAutoImport", false);
    settings.insert("downloadMetadata", false);
    const auto external = home + "/external.wav";
    check("external", publish(external, settings, seeded).isEmpty()
          && source == read(external) && read(home + "/external.jpg").startsWith("\xff\xd8")
          && read(home + "/external.lrc").contains("[00:00.123]Test")
          && LocalLyricsReader::read(external).value("source") == "sidecar"
          && !QFile::exists(home + "/external.json"));
    settings.insert("downloadLyrics", false);
    settings.insert("downloadCover", false);
    settings.insert("downloadEmbed", true);
    const auto disabled = dir + "/disabled.wav";
    check("disabled", publish(disabled, settings, seeded).isEmpty() && source == read(disabled)
          && !QFile::exists(dir + "/disabled.lrc") && !QFile::exists(dir + "/disabled.jpg")
          && !DownloadFiles::records().value(disabled).contains("lyrics")
          && !DownloadFiles::records().value(disabled).contains("cover"));
    const auto imported = DownloadFiles::importedSongs();
    check("auto-import", imported.keys() == QStringList{embedded} && imported[embedded].value("artist") == "乙"
          && !imported[embedded].contains("lyrics") && !imported[embedded].contains("translate"));

    const auto invalid = dir + "/invalid.aac";
    const auto broken = home + "/invalid.aac";
    write(broken, "unsupported");
    const auto fallback = publish(invalid, defaults, broken);
    check("fallback", fallback.contains("歌词") && fallback.contains("封面") && read(invalid) == "unsupported"
          && read(dir + "/invalid.lrc").contains("[00:19.530]End") && !QImage(dir + "/invalid.jpg").isNull());

    auto legacyRecord = [](const QString &title) {
        return QStringLiteral(R"({"title":"%1","artist":"","cover":"","duration":60,"hash":"","lyrics":[],"translate":[]})")
            .arg(title).toUtf8();
    };
    const auto collision = dir + "/collision.wav";
    check("collision", QFile::copy(seeded, collision) && write(dir + "/collision.lrc", "original")
          && write(dir + "/collision.jpg", "original") && write(dir + "/collision.json", legacyRecord("旧"))
          && !DownloadFiles::record(collision, defaults).isEmpty()
          && read(dir + "/collision.lrc") == "original" && read(dir + "/collision.jpg") == "original"
          && read(dir + "/collision.json") == legacyRecord("旧"));
    const auto legacy = dir + "/legacy.wav";
    check("unregistered-with-json", QFile::copy(seeded, legacy) && write(dir + "/legacy.json", legacyRecord("历史")));

    const auto previous = dir + "/WanMusic/";
    check("unregistered-nested", QDir().mkpath(previous) && QDir().mkpath(dir + "/other")
          && QFile::copy(seeded, previous + "prior.wav") && write(previous + "prior.json", legacyRecord("旧目录"))
          && QFile::copy(seeded, previous + "unrelated.wav") && QFile::copy(seeded, dir + "/other/skip.wav")
          && write(dir + "/other/skip.json", legacyRecord("跳过")));

    check("unrelated-fixtures", QFile::copy(seeded, dir + "/personal.wav")
          && QFile::copy(seeded, dir + "/other-app.wav")
          && write(dir + "/other-app.json", R"({"title":"私人录音","duration":60})")
          && QFile::copy(seeded, dir + "/broken.wav") && write(dir + "/broken.json", "{"));
    DownloadedMusicModel model;
    model.setDownloadDir(dir);
    model.reload();
    auto find = [&](const QString &name) {
        for (int i = 0; i < model.rowCount(); ++i) {
            if (model.get(i).value("fileName") == name)
                return model.get(i);
        }
        return QVariantMap();
    };
    check("model", waitForUi([&] { return model.rowCount() == 5; })
          && find("prior.wav").isEmpty()
          && find("unrelated.wav").isEmpty() && find("skip.wav").isEmpty()
          && find("legacy.wav").isEmpty() && find("collision.wav").value("title") == "甲"
          && find("embedded.wav").value("providerId") == "webdav"
          && find("embedded.wav").value("quality") == 2 && find("external.wav").value("artist") == "乙");
    check("unrelated-hidden", find("personal.wav").isEmpty() && find("other-app.wav").isEmpty()
          && find("broken.wav").isEmpty() && QFile::exists(dir + "/personal.wav"));
    QFile::remove(collision);
    DownloadFiles::forget(collision);
    model.reload();
    check("owned-only", waitForUi([&] { return find("collision.wav").isEmpty(); })
          && !DownloadFiles::records().contains(collision) && read(dir + "/collision.lrc") == "original"
          && read(dir + "/collision.jpg") == "original" && QFile::exists(dir + "/collision.json"));
    QFile::remove(invalid);
    DownloadFiles::forget(invalid);
    model.reload();
    check("cleanup", waitForUi([&] { return find("invalid.aac").isEmpty(); })
          && !QFile::exists(dir + "/invalid.jpg") && !QFile::exists(dir + "/invalid.lrc"));
    QFile::remove(external);
    QFile::remove(embedded);
    model.reload();
    check("missing-files", waitForUi([&] { return model.rowCount() == 1; })
          && DownloadFiles::importedSongs().isEmpty());

    const auto partial = dir + "/partial.wav";
    auto partialMeta = defaults;
    partialMeta.insert("downloadCover", false);
    const auto prepared = home + "/partial.wav";
    check("one-fallback", QFile::copy(seeded, prepared)
          && DownloadFiles::prepare(prepared, partial, partialMeta).isEmpty()
          && QFile::rename(prepared, partial) && DownloadFiles::record(partial, defaults).contains("封面")
          && !QImage(dir + "/partial.jpg").isNull() && !QFile::exists(dir + "/partial.lrc")
          && LocalLyricsReader::read(partial).value("lyrics").toList().size() == 2);

    auto artworkOnly = defaults;
    artworkOnly.insert("downloadLyrics", false);
    artworkOnly.insert("downloadMetadata", false);
    const auto imageOnly = dir + "/artwork.wav";
    check("artwork-only", publish(imageOnly, artworkOnly, seeded).isEmpty()
          && !CoverHelper::readCoverFromTag(imageOnly, home + "/covers").isEmpty()
          && !LocalLyricsReader::read(imageOnly).value("found").toBool()
          && LocalMedia::readAudioInfo(imageOnly).value("title") == "原始");
    model.syncSidecar(QUrl::fromLocalFile(imageOnly).toString());
    check("sync", waitForUi([&] { return find("artwork.wav").value("title") == "原始"; })
          && find("artwork.wav").value("providerId") == "webdav" && !QFile::exists(dir + "/artwork.json"));

    const auto codecs = qEnvironmentVariable("WANMUSIC_TAGS101_CODECS");
    if (!codecs.isEmpty()) {
        for (const auto &ext : {"flac", "mp3", "m4a", "ogg", "opus", "wav"}) {
            const auto path = dir + "/test." + ext;
            check(ext, publish(path, defaults, codecs + "/fixture." + ext).isEmpty()
                  && LocalMedia::readAudioInfo(path).value("artist") == "乙"
                  && LocalLyricsReader::read(path).value("lyrics").toList().size() == 2
                  && !CoverHelper::readCoverFromTag(path, home + "/covers").isEmpty());
        }
    }
}
