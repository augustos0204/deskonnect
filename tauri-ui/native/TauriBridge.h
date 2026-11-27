// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

class QApplication;
class MainWindow;

class TauriBridge
{
public:
  static int run(QApplication &app, MainWindow &window);
};
