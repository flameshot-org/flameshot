// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QDir>
#include <QString>

/// Remove the KDSingleApplication lock file for `appName` in `dir` if it names
/// our own PID.
///
/// We don't hold the lock yet, so such a file was left behind by an instance
/// that got killed. QLockFile keeps it because that PID is running, and in
/// Flatpak Flameshot gets the same PID on every start.
void removeStaleInstanceLock(const QDir& dir, const QString& appName);
