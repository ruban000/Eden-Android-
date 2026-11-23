// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// Generated with:
// find src/qt_common -type f -exec grep -e "#include <Q" {} \; | sort | uniq | grep -v "Web\|DBus\|Media\|OpenGL\|Capture\|Camera"

#include <QByteArray>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QFuture>
#include <QFutureWatcher>
#include <QGuiApplication>
#include <QIcon>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QMessageBox>
#include <QMetaType>
#include <QObject>
#include <QOffscreenSurface>
#include <QPainter>
#include <QProcess>
#include <QRegularExpression>
#include <QRunnable>
#include <QSettings>
#include <QStandardItem>
#include <QStandardItemModel>
#include <QStandardPaths>
#include <QString>
#include <QStringList>
#include <QStringLiteral>
#include <QSurface>
#include <QtConcurrentRun>
#include <QtGlobal>
#include <QThread>
#include <QThreadPool>
#include <QUrl>
#include <QVector>
#include <QWindow>
