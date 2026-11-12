#include "ouga-tests.h"

void OugaTests::widgetIndependentTaskbarWindow() {
    FakeRunner runner;
    QWidget launcher;
    launcher.setWindowFlags(Qt::Window | Qt::WindowStaysOnTopHint);
    launcher.show();
    OugaFlashWindow window(&launcher, &runner, dir + "/logs");
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(window.isWindow());
    QVERIFY(!window.parentWidget());
    QVERIFY(!window.windowFlags().testFlag(Qt::WindowStaysOnTopHint));
    QVERIFY(window.windowFlags().testFlag(Qt::WindowMinimizeButtonHint));
#ifdef Q_OS_WIN
    const HWND handle = reinterpret_cast<HWND>(window.winId());
    QVERIFY(GetWindow(handle, GW_OWNER) == nullptr);
    const LONG_PTR styles = GetWindowLongPtr(handle, GWL_EXSTYLE);
    QVERIFY(!(styles & WS_EX_TOPMOST));
    QVERIFY(!(styles & WS_EX_TOOLWINDOW));
#endif
    window.showMinimized();
    QTRY_VERIFY(window.isMinimized());
#ifdef Q_OS_WIN
    QVERIFY(IsIconic(handle));
    QVERIFY(GetWindow(handle, GW_OWNER) == nullptr);
#endif
    window.showNormal();
    QTRY_VERIFY(!window.isMinimized());
    QVERIFY(window.isVisible());
    QVERIFY(runner.trace.isEmpty());
  }

void OugaTests::widgetLauncherLifetime() {
    FakeRunner runner;
    auto launcher = new QWidget;
    QPointer<OugaFlashWindow> window =
        new OugaFlashWindow(launcher, &runner, dir + "/logs");
    window->show();
    delete launcher;
    QTRY_VERIFY(window.isNull());
    QVERIFY(runner.trace.isEmpty());
  }

void OugaTests::widgetDefaultGeometryAndCentering_data() {
    QTest::addColumn<bool>("withParent");
    QTest::newRow("launcher-screen") << true;
    QTest::newRow("standalone-screen") << false;
  }

void OugaTests::widgetDefaultGeometryAndCentering() {
    QFETCH(bool, withParent);
    FakeRunner runner;
    QWidget launcher;
    auto targetScreen = QApplication::primaryScreen();
    QVERIFY(targetScreen);
    const QRect available = targetScreen->availableGeometry();
    launcher.resize(200, 100);
    launcher.move(available.topLeft() + QPoint(20, 30));
    if (withParent)
      launcher.show();
    OugaFlashWindow window(withParent ? &launcher : nullptr, &runner,
                           dir + "/logs");
    QCOMPARE(window.minimumSize(), QSize(779, 656));
    window.show();
    QTRY_COMPARE(window.size(), QSize(779, 656));
    auto centered = [&] {
      const QPoint delta = window.frameGeometry().center() -
                           (withParent ? launcher.screen() : window.screen())
                               ->availableGeometry().center();
      return qAbs(delta.x()) <= 1 && qAbs(delta.y()) <= 1;
    };
    QTRY_VERIFY(centered());
    window.hide();
    window.move(available.topLeft() + QPoint(30, 40));
    window.show();
    QTRY_VERIFY(centered());
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(!window.isBusy());
  }

void OugaTests::widgetCompactLayout_data() {
    QTest::addColumn<bool>("afterSales");
    QTest::addColumn<QSize>("windowSize");
    QTest::newRow("compact-full") << false << QSize(779, 656);
    QTest::newRow("compact-sales") << true << QSize(779, 656);
    QTest::newRow("expanded-full") << false << QSize(866, 729);
    QTest::newRow("expanded-sales") << true << QSize(866, 729);
  }

void OugaTests::widgetCompactLayout() {
    QFETCH(bool, afterSales);
    QFETCH(QSize, windowSize);
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.resize(windowSize);
    window.show();
    window.findChild<QCheckBox *>("AfterSalesPackageModeCheckBox")
        ->setChecked(afterSales);
    QCoreApplication::processEvents();
    QCOMPARE(window.size(), windowSize);
    QVERIFY(window.grab().save(dir + "/layout.png"));
    for (auto control : window.findChildren<QWidget *>()) {
      if (!control->isVisible() ||
          !(qobject_cast<QPushButton *>(control) ||
            qobject_cast<QLineEdit *>(control) ||
            qobject_cast<QComboBox *>(control) ||
            qobject_cast<QCheckBox *>(control) ||
            qobject_cast<QProgressBar *>(control) ||
            control->inherits("QGroupBox")))
        continue;
      auto parent = control->parentWidget();
      const QRect geometry = control->geometry();
      const QString message =
          QString("%1 extends beyond %2: child=(%3,%4 %5x%6), parent=%7x%8")
              .arg(control->objectName(),
                   parent ? parent->objectName() : QString())
              .arg(geometry.x()).arg(geometry.y())
              .arg(geometry.width()).arg(geometry.height())
              .arg(parent ? parent->width() : 0)
              .arg(parent ? parent->height() : 0);
      QVERIFY2(parent && parent->rect().contains(control->geometry()),
               qPrintable(message));
    }
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(!window.isBusy());
  }

void OugaTests::widgetIsInert() {
    auto applicationStyle = QApplication::style();
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    QTest::qWait(30);
    QVERIFY(!window.isBusy());
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(runner.trace.isEmpty());
    auto table = window.findChild<QTableWidget *>("OugaPartitionTableDataGrid");
    QVERIFY(table);
    QCOMPARE(table->rowCount(), 0);
    QCOMPARE(table->columnCount(), 4);
    QVERIFY(!table->wordWrap());
    QCOMPARE(QApplication::style(), applicationStyle);
    auto referenceStyle = window.findChild<QStyle *>(
        "OugaReferenceCheckboxStyle", Qt::FindDirectChildrenOnly);
    QVERIFY(referenceStyle);
    QCOMPARE(window.font().family(), QString("Microsoft YaHei UI"));
    for (auto card : window.findChildren<QGroupBox *>())
      QCOMPARE(card->font().family(), QString("Microsoft YaHei UI"));
    for (auto box : window.findChildren<QCheckBox *>()) {
      QCOMPARE(box->font().family(), QString("Microsoft YaHei UI"));
      QCOMPARE(box->style()->pixelMetric(QStyle::PM_IndicatorWidth),
               referenceStyle->pixelMetric(QStyle::PM_IndicatorWidth));
    }
    QCOMPARE(table->horizontalHeaderItem(1)->text(), QString("名称"));
    QCOMPARE(table->horizontalHeaderItem(2)->text(), QString("大小"));
    QCOMPARE(table->horizontalHeaderItem(3)->text(), QString("文件路径"));
    QVERIFY(window.findChildren<QTabWidget *>().isEmpty());
    auto check = [&](const char *name) {
      return window.findChild<QCheckBox *>(name);
    };
    QVERIFY(check("FullPackageModeCheckBox")->isChecked());
    QVERIFY(!check("AfterSalesPackageModeCheckBox")->isChecked());
    QVERIFY(check("PartitionTableValidationEnabledCheckBox")->isChecked());
    QVERIFY(check("ClearDataCheckBox")->isChecked());
    QVERIFY(check("AutoRebootOugaCheckBox")->isChecked());
    QVERIFY(check("AfterSalesClearDataCheckBox")->isChecked());
    QVERIFY(check("AfterSalesAutoRebootCheckBox")->isChecked());
    QVERIFY(check("AfterSalesFastbootDModeToggle")->isChecked());
    QVERIFY(!check("FlashABCheckBox")->isChecked());
    QVERIFY(!check("FixSuperCheckBox")->isChecked());
    QVERIFY(!check("PureFBDCheckBox")->isChecked());
    check("FlashABCheckBox")->setChecked(true);
    check("FixSuperCheckBox")->setChecked(true);
    QVERIFY(!check("FlashABCheckBox")->isChecked());
    check("PureFBDCheckBox")->setChecked(true);
    QVERIFY(!check("FixSuperCheckBox")->isChecked());
    check("PureFBDCheckBox")->setChecked(false);
    QVERIFY(!check("FlashABCheckBox")->isChecked());
    check("PartitionTableValidationDisabledCheckBox")->setChecked(true);
    QVERIFY(!check("PartitionTableValidationEnabledCheckBox")->isChecked());
    check("PartitionTableValidationDisabledCheckBox")->setChecked(false);
    QVERIFY(check("PartitionTableValidationEnabledCheckBox")->isChecked());
    auto preset = window.findChild<QComboBox *>("PayloadPartitionComboBox");
    QVERIFY(preset->isEditable());
    QCOMPARE(preset->count(), 4);
    QCOMPARE(preset->findText("boot"), -1);
    QCOMPARE(preset->findText("init_boot"), -1);
    QCOMPARE(preset->itemText(1), QString("高通修复FastbootD关键分区"));
    QCOMPARE(preset->itemText(2), QString("联发科修复FastbootD关键分区"));
    auto salesPreset = window.findChild<QComboBox *>("AfterSalesPayloadPartitionComboBox");
    QVERIFY(salesPreset);
    QCOMPARE(salesPreset->count(), 4);
    QCOMPARE(salesPreset->findText("boot"), -1);
    QCOMPARE(salesPreset->findText("init_boot"), -1);
    // Clicking the editable text opens the scheme list, as in the reference.
    QVERIFY(window.isVisible() || (window.show(), QTest::qWaitForWindowExposed(&window)));
    QTest::mouseClick(preset->lineEdit(), Qt::LeftButton);
    QTRY_VERIFY(preset->view()->isVisible());
    preset->hidePopup();
    QTRY_VERIFY(!preset->view()->isVisible());
    auto stop = window.findChild<QPushButton *>("OugaFlashStopPanel");
    QVERIFY(stop->isEnabled());
    stop->click();
    QVERIFY(window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")
                ->toPlainText()
                .contains("当前无可停止的任务"));
    QVERIFY(runner.trace.isEmpty());
    for (auto b : window.findChildren<QPushButton *>()) {
      QVERIFY(b->text() != "确认并执行…");
      QVERIFY(b->text() != "生成计划");
      QVERIFY(b->text() != "读取设备");
      QVERIFY(b->text() != "生成Super");
    }
    QVERIFY(!window.findChild<QPushButton *>("SelectPayloadFileButton")
                 ->icon()
                 .isNull());
    auto clippedControl = [&]() -> QString {
      for (auto control : window.findChildren<QWidget *>()) {
        if (!control->isVisible() || !(qobject_cast<QPushButton *>(control) ||
                                       qobject_cast<QLineEdit *>(control) ||
                                       qobject_cast<QComboBox *>(control)))
          continue;
        auto parent = control->parentWidget();
        if (parent && !parent->rect().contains(control->geometry()))
          return control->objectName() + " extends beyond " +
                 parent->objectName();
      }
      return {};
    };
    QString clipped = clippedControl();
    QVERIFY2(clipped.isEmpty(), qPrintable(clipped));
    QVERIFY(window.grab().save(dir + "/full.png"));
    check("AfterSalesPackageModeCheckBox")->setChecked(true);
    QVERIFY(!check("FullPackageModeCheckBox")->isChecked());
    QVERIFY(!window.findChild<QPushButton *>("AfterSalesUnpackPayloadButton")
                 ->isEnabled());
    QVERIFY(
        !window.findChild<QWidget *>("PartitionTableValidationSettingPanel")
             ->isEnabled());
    QCoreApplication::processEvents();
    clipped = clippedControl();
    QVERIFY2(clipped.isEmpty(), qPrintable(clipped));
    QVERIFY(window.grab().save(dir + "/sales.png"));
    check("AfterSalesBootloaderModeToggle")->setChecked(true);
    QVERIFY(!check("AfterSalesFastbootDModeToggle")->isChecked());
    check("AfterSalesAutoBrickRecoveryModeToggle")->setChecked(true);
    QVERIFY(!check("AfterSalesBootloaderModeToggle")->isChecked());
    check("AfterSalesAutoBrickRecoveryModeToggle")->setChecked(false);
    QVERIFY(!check("AfterSalesFastbootDModeToggle")->isChecked());
    check("AfterSalesPackageModeCheckBox")->setChecked(false);
    QVERIFY(check("FullPackageModeCheckBox")->isChecked());
    QVERIFY(runner.trace.isEmpty());
    window.findChild<QPushButton *>("StartFlashButton")->click();
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(!window.isBusy());
    QVERIFY(window.close());
  }

void OugaTests::widgetTableAndPageCache() {
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    QString full = dir + "/全量 包", sales = dir + "/售后 包";
    QVERIFY(QDir().mkpath(full));
    QVERIFY(QDir().mkpath(sales + "/IMAGES"));
    QVERIFY(put(full + "/boot.img", QByteArray(512, 'b')));
    QVERIFY(put(full + "/xbl.img", QByteArray(512, 'x')));
    QVERIFY(put(sales + "/IMAGES/dtbo.img", QByteArray(512, 'd')));
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    folder->setText(full);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY(!window.isBusy());
    auto table = window.findChild<QTableWidget *>("OugaPartitionTableDataGrid");
    QCOMPARE(table->rowCount(), 2);
    QCOMPARE(table->item(0, 1)->text(), QString("boot"));
    QVERIFY(!(table->item(0, 1)->flags() & Qt::ItemIsEditable));
    QVERIFY(!(table->item(0, 2)->flags() & Qt::ItemIsEditable));
    QVERIFY(table->item(0, 3)->flags() & Qt::ItemIsEditable);
    auto all = window.findChild<QCheckBox *>("SelectAllCheckBox");
    QCOMPARE(all->checkState(), Qt::Checked);
    all->setCheckState(Qt::Unchecked);
    QCOMPARE(table->item(0, 0)->checkState(), Qt::Unchecked);
    table->item(0, 0)->setCheckState(Qt::Checked);
    QCOMPARE(all->checkState(), Qt::PartiallyChecked);
    QString replacement = dir + "/替换 boot.img";
    QVERIFY(put(replacement, QByteArray(1024, 'r')));
    table->item(0, 3)->setText(replacement);
    QTRY_VERIFY(!window.isBusy());
    QCOMPARE(table->item(0, 1)->text(), QString("boot"));
    QCOMPARE(table->item(0, 3)->text(), replacement);
    QCOMPARE(table->item(0, 0)->checkState(), Qt::Checked);
    QCOMPARE(table->item(0, 3)->toolTip(), replacement);
    table->item(0, 3)->setText(dir + "/缺失.img");
    QTRY_VERIFY(!window.isBusy());
    QCOMPARE(table->item(0, 3)->text(), replacement);
    auto salesMode =
        window.findChild<QCheckBox *>("AfterSalesPackageModeCheckBox");
    salesMode->setChecked(true);
    QCOMPARE(table->rowCount(), 0);
    auto salesFolder =
        window.findChild<QLineEdit *>("AfterSalesFlashPackTextBox");
    salesFolder->setText(sales);
    QVERIFY(QMetaObject::invokeMethod(salesFolder, "editingFinished"));
    QTRY_VERIFY(!window.isBusy());
    QCOMPARE(table->rowCount(), 1);
    QCOMPARE(table->item(0, 1)->text(), QString("dtbo"));
    window.findChild<QCheckBox *>("FullPackageModeCheckBox")->setChecked(true);
    QCOMPARE(table->rowCount(), 2);
    QCOMPARE(table->item(0, 3)->text(), replacement);
    QCOMPARE(table->item(1, 0)->checkState(), Qt::Unchecked);
    QCOMPARE(folder->text(), full);
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(window.grab().save(dir + "/loaded-table.png"));
    QVERIFY(window.close());
  }

void OugaTests::widgetOutputDirectoryWaitsForPayload_data() {
    QTest::addColumn<bool>("drop");
    QTest::addColumn<bool>("imagesDirectory");
    QTest::newRow("typed-output") << false << false;
    QTest::newRow("dropped-output") << true << false;
    QTest::newRow("typed-images") << false << true;
    QTest::newRow("dropped-images") << true << true;
  }

void OugaTests::widgetOutputDirectoryWaitsForPayload() {
    QFETCH(bool, drop);
    QFETCH(bool, imagesDirectory);
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    const QString source = dir + "/OTA.zip";
    const QString output = dir + (imagesDirectory ? "/Images" : "/解包 输出");
    QVERIFY(put(source, "PK test archive"));
    QVERIFY(QDir().mkpath(output));
    window.findChild<QLineEdit *>("PayloadFilePathTextBox")->setText(source);
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    if (drop) {
      QMimeData mime;
      mime.setUrls({QUrl::fromLocalFile(output)});
      QDragEnterEvent drag(QPoint(30, 120), Qt::CopyAction, &mime, Qt::LeftButton,
                           Qt::NoModifier);
      QApplication::sendEvent(&window, &drag);
      QVERIFY(!drag.isAccepted());
      QDropEvent event(QPointF(30, 120), Qt::CopyAction, &mime, Qt::LeftButton,
                       Qt::NoModifier);
      QApplication::sendEvent(&window, &event);
      QVERIFY(!event.isAccepted());
      QVERIFY(folder->text().isEmpty());
      QVERIFY(!window.isBusy());
      QVERIFY(runner.trace.isEmpty());
      return;
    } else {
      folder->setText(output);
      QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    }
    QTRY_VERIFY(!window.isBusy());
    QCOMPARE(folder->text(), output);
    QCOMPARE(window.findChild<QTableWidget *>("OugaPartitionTableDataGrid")
                 ->rowCount(), 0);
    const QString log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")
                            ->toPlainText();
    QVERIFY(log.contains("成功加载 0 个镜像文件，已自动全选"));
    QVERIFY(!log.contains("没有可确定用途") && !log.contains("已停止/失败"));
    auto progress = window.findChild<QProgressBar *>("FlashProgressBar");
    QCOMPARE(progress->value(), 0);
    QVERIFY(QDir(output).entryList(QDir::AllEntries | QDir::NoDotAndDotDot)
                .isEmpty());
    QVERIFY(window.grab().save(dir + "/waiting-for-payload.png"));
    window.findChild<QPushButton *>("StartFlashButton")->click();
    QVERIFY(!window.isBusy());
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(window.close());
  }

void OugaTests::widgetOutputClearsPreviousImages() {
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    const QString ready = dir + "/ready", output = dir + "/output";
    QVERIFY(QDir().mkpath(ready));
    QVERIFY(QDir().mkpath(output));
    QVERIFY(put(ready + "/boot.img", QByteArray(512, 'b')));
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    auto table = window.findChild<QTableWidget *>("OugaPartitionTableDataGrid");
    folder->setText(ready);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY(!window.isBusy());
    QCOMPARE(table->rowCount(), 1);
    window.findChild<QProgressBar *>("FlashProgressBar")->setValue(100);
    folder->setText(output);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY(!window.isBusy());
    QCOMPARE(table->rowCount(), 0);
    window.findChild<QCheckBox *>("AfterSalesPackageModeCheckBox")->setChecked(true);
    window.findChild<QCheckBox *>("FullPackageModeCheckBox")->setChecked(true);
    QCOMPARE(table->rowCount(), 0);
    QCOMPARE(folder->text(), output);
    window.findChild<QPushButton *>("StartFlashButton")->click();
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(!window.isBusy());
  }

void OugaTests::widgetOutputStillValidatesCandidates_data() {
    QTest::addColumn<QString>("kind");
    QTest::addColumn<bool>("loaded");
    for (const QString kind : {"root", "bad-sparse"})
      QTest::newRow(qPrintable(kind)) << kind << true;
    for (const QString kind : {"images", "IMAGES", "RADIO", "bad-rawprogram", "ambiguous-sales"})
      QTest::newRow(qPrintable(kind)) << kind << false;
  }

void OugaTests::widgetOutputStillValidatesCandidates() {
    QFETCH(QString, kind);
    QFETCH(bool, loaded);
    const QString output = dir + "/包 中文路径";
    QString contents = output;
    if (kind == "images" || kind == "IMAGES" || kind == "RADIO")
      contents += "/" + kind;
    if (kind == "ambiguous-sales")
      contents += "/IMAGES/my_company";
    QVERIFY(QDir().mkpath(contents));
    if (kind == "bad-rawprogram")
      QVERIFY(put(contents + "/rawprogram0.xml", "<data><program"));
    else if (kind == "ambiguous-sales") {
      QVERIFY(put(contents + "/first.img", "1"));
      QVERIFY(put(contents + "/second.img", "2"));
    } else {
      auto bytes = kind == "bad-sparse" ? ::sparse() : QByteArray(512, 'b');
      if (kind == "bad-sparse")
        bytes.chop(1);
      QVERIFY(put(contents + "/boot.img", bytes));
    }
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    folder->setText(output);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY(!window.isBusy());
    QCOMPARE(window.findChild<QTableWidget *>("OugaPartitionTableDataGrid")
                 ->rowCount(), loaded ? 1 : 0);
    const QString log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")
                            ->toPlainText();
    QVERIFY(!log.contains("已停止/失败"));
    QVERIFY(log.contains(QString("成功加载 %1 个镜像文件，已自动全选").arg(loaded ? 1 : 0)));
    QVERIFY(!log.contains("已选择解包输出目录"));
    QVERIFY(runner.trace.isEmpty());
  }

void OugaTests::widgetSaleFolderDrop_data() {
    QTest::addColumn<QString>("layout");
    QTest::addColumn<bool>("accepted");
    QTest::newRow("both-folders") << "both" << true;
    QTest::newRow("multiple-folders-first-only") << "both-multiple" << true;
    QTest::newRow("images-only") << "images" << false;
    QTest::newRow("radio-only") << "radio" << false;
    QTest::newRow("file-instead-of-folder") << "file" << false;
  }

void OugaTests::widgetSaleFolderDrop() {
    QFETCH(QString, layout);
    QFETCH(bool, accepted);
    const QString pack = dir + "/pack";
    QVERIFY(QDir().mkpath(pack));
    if (layout != "radio") {
      QVERIFY(QDir().mkpath(pack + "/IMAGES"));
      QVERIFY(put(pack + "/IMAGES/boot.img", "boot"));
    }
    if (layout.startsWith("both") || layout == "radio")
      QVERIFY(QDir().mkpath(pack + "/RADIO"));
    if (layout == "file") QVERIFY(put(pack + "/RADIO", "file"));
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.findChild<QCheckBox *>("AfterSalesPackageModeCheckBox")->setChecked(true);
    auto folder = window.findChild<QLineEdit *>("AfterSalesFlashPackTextBox");
    const QString previous = folder->text();
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(pack)});
    if (layout == "both-multiple")
      mime.setUrls({QUrl::fromLocalFile(pack), QUrl::fromLocalFile(dir)});
    QDragEnterEvent drag(QPoint(30, 120), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &drag);
    QVERIFY(drag.isAccepted());
    QDropEvent drop(QPointF(30, 120), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &drop);
    QTRY_VERIFY(!window.isBusy());
    QCOMPARE(drop.isAccepted(), accepted);
    QCOMPARE(folder->text(), accepted ? pack : previous);
    QCOMPARE(window.findChild<QTableWidget *>("OugaPartitionTableDataGrid")->rowCount(), accepted ? 1 : 0);
    const QString log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")->toPlainText();
    QCOMPARE(log.contains("蜡笔，这不是一个散包文件夹哦！"), !accepted);
    QVERIFY(runner.trace.isEmpty());
  }

void OugaTests::widgetSalesEmptyDirectoryLoadsNoImages() {
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.findChild<QCheckBox *>("AfterSalesPackageModeCheckBox")->setChecked(true);
    auto folder = window.findChild<QLineEdit *>("AfterSalesFlashPackTextBox");
    folder->setText(dir);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY(!window.isBusy());
    const QString log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")
                            ->toPlainText();
    QVERIFY(log.contains("已加载 0 个镜像文件"));
    QVERIFY(!log.contains("已停止/失败"));
    QVERIFY(!log.contains("已选择解包输出目录"));
    QVERIFY(runner.trace.isEmpty());
  }

void OugaTests::widgetZipPayloadPreparation_data() {
    QTest::addColumn<bool>("imagesDirectory");
    QTest::addColumn<bool>("corruptOutput");
    QTest::addColumn<QString>("toolConfiguration");
    QTest::newRow("zip-output-folder") << false << false << "configured";
    QTest::newRow("zip-existing-images-folder") << true << false << "configured";
    QTest::newRow("zip-corrupt-extracted-image") << false << true << "configured";
    QTest::newRow("zip-bundled-tools-unconfigured") << false << false << "bundled";
    QTest::newRow("zip-bundled-tools-empty-settings") << false << false << "empty";
    QTest::newRow("zip-bundled-tools-stale-settings") << true << false << "stale";
  }

void OugaTests::widgetZipPayloadPreparation() {
    QFETCH(bool, imagesDirectory);
    QFETCH(bool, corruptOutput);
    QFETCH(QString, toolConfiguration);
    QSettings settings;
    const QVariant old7z = settings.value("Ouga/7z");
    const QVariant oldPayload = settings.value("Ouga/payload");
    const auto restore = qScopeGuard([&] {
      for (const auto &entry : {qMakePair(QString("Ouga/7z"), old7z),
                                qMakePair(QString("Ouga/payload"), oldPayload)}) {
        if (entry.second.isValid())
          settings.setValue(entry.first, entry.second);
        else
          settings.remove(entry.first);
      }
    });
    const QString helper = QCoreApplication::applicationFilePath();
    if (toolConfiguration == "configured") {
      settings.setValue("Ouga/7z", helper);
      settings.setValue("Ouga/payload", helper);
    } else {
      // Only test executables are discoverable here, never installed tools.
      const QString tools = ResourceExtractor::getResourcePath();
      QVERIFY(QDir().mkpath(tools + "/bin/7zip"));
      QVERIFY(QFile::copy(helper, tools + "/bin/7zip/7z.exe"));
      QVERIFY(put(tools + "/bin/7zip/7z.dll", "inert format-library fixture"));
      QVERIFY(QFile::copy(helper, tools + "/payload-dumper-go.exe"));
      for (const QString key : {"7z", "payload"}) {
        if (toolConfiguration == "bundled")
          settings.remove("Ouga/" + key);
        else
          settings.setValue("Ouga/" + key, toolConfiguration == "empty"
              ? QString() : dir + "/removed/" + key + ".exe");
      }
    }
    const QString sourceDirectory = dir + "/输入 ZIP";
    const QString output = dir + (imagesDirectory ? "/Images"
                               : corruptOutput ? "/corrupt-output" : "/解包 输出");
    QVERIFY(QDir().mkpath(sourceDirectory));
    QVERIFY(QDir().mkpath(output));
    const QString source = sourceDirectory + "/OTA.mock-archive";
    const QByteArray sourceBytes("PK test-only archive");
    QVERIFY(put(source, sourceBytes));
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    window.findChild<QLineEdit *>("PayloadFilePathTextBox")->setText(source);
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    folder->setText(output);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY(!window.isBusy());
    const bool previousDialogPolicy =
        QApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, true);
    const auto restoreDialogs = qScopeGuard([&] {
      QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, previousDialogPolicy);
    });
    int unexpectedFileDialogs = 0;
    QTimer dialogGuard;
    dialogGuard.setInterval(1);
    connect(&dialogGuard, &QTimer::timeout, &window, [&] {
      for (QWidget *widget : QApplication::topLevelWidgets())
        if (auto dialog = qobject_cast<QFileDialog *>(widget))
          if (dialog->isVisible()) {
            ++unexpectedFileDialogs;
            dialog->reject();
          }
    });
    dialogGuard.start();
    auto progress = window.findChild<QProgressBar *>("FlashProgressBar");
    auto preparation = window.findChild<OugaPreparation *>();
    QVERIFY(progress && preparation);
    QList<int> archiveValues, payloadValues;
    bool extractionReset = false;
    connect(preparation, &OugaPreparation::archiveProgress, &window,
            [&](int percent) {
              archiveValues << percent;
              QCOMPARE(progress->value(), percent);
              QCOMPARE(progress->property("rate").toString(),
                       QString("解压中 %1%").arg(percent));
              if (percent == 42)
                QVERIFY(window.grab().save(dir + "/archive-progress.png"));
            });
    connect(preparation, &OugaPreparation::busyChanged, &window, [&](bool busy) {
      if (busy && progress->property("rate").toString() == "解包中...") {
        QCOMPARE(progress->value(), 0);
        extractionReset = true;
      }
    });
    connect(preparation, &OugaPreparation::payloadProgress, &window, [&](int percent) {
      payloadValues << percent;
      QCOMPARE(progress->value(), percent);
      QCOMPARE(progress->property("rate").toString(), QString("解包中 %1%").arg(percent));
      if (percent == 99)
        QVERIFY(window.grab().save(dir + "/payload-progress.png"));
    });
    window.findChild<QPushButton *>("UnpackPayloadButton")->click();
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 10000);
    QCOMPARE(unexpectedFileDialogs, 0);
    QCOMPARE(archiveValues, (QList<int>{0, 12, 42, 64, 80, 99, 100}));
    QVERIFY(extractionReset);
    // This helper exits immediately after its single terminal update. The
    // terminal may coalesce that frame; verify monotonic sampled progress and
    // verified completion here. Delayed counter fixtures test each update.
    QVERIFY(!payloadValues.isEmpty());
    QCOMPARE(payloadValues.first(), 0);
    int previous = -1;
    for (int percent : payloadValues) {
      QVERIFY(percent > previous && percent <= (corruptOutput ? 99 : 100));
      previous = percent;
    }
    if (!corruptOutput) QCOMPARE(payloadValues.last(), 100);
    QCOMPARE(progress->value(), payloadValues.last());
    QCOMPARE(progress->property("rate").toString(), corruptOutput ? QString("已停止") : QString("完成"));
    const QString images = imagesDirectory ? output : output + "/images";
    QVERIFY(QFileInfo::exists(images + "/boot.img"));
    QVERIFY(!QFileInfo::exists(images + "/images"));
    auto table = window.findChild<QTableWidget *>("OugaPartitionTableDataGrid");
    QCOMPARE(table->rowCount(), corruptOutput ? 0 : 1);
    const QString log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")
                            ->toPlainText();
    QVERIFY(log.contains("正在预解压 payload.bin..."));
    QVERIFY(log.contains("正在从 ZIP 解压 payload.bin ("));
    QVERIFY(log.contains("payload.bin 解压完成"));
    QVERIFY(log.contains("开始解包，输出将实时显示在日志窗口中。"));
    QVERIFY(log.contains("发现 1 个分区: boot"));
    QVERIFY(log.contains("开始解包分区..."));
    QVERIFY(!log.contains("解压及路径校验成功"));
    QVERIFY(!log.contains("Path = "));
    QVERIFY(!log.contains("Everything is Ok"));
    QVERIFY(!log.contains("ops/s"));
    QVERIFY(!log.contains(QChar(0x1b)));
    if (corruptOutput) {
      QVERIFY(log.contains("[提取] boot.img... 失败"));
      QVERIFY(!log.contains("[提取] boot.img... OK"));
      QVERIFY(log.contains("SHA-256 不符"));
      QVERIFY(!log.contains("文件已准备"));
      window.findChild<QPushButton *>("StartFlashButton")->click();
    } else {
      QCOMPARE(folder->text(), images);
      QCOMPARE(table->item(0, 1)->text(), QString("boot"));
      QCOMPARE(QFileInfo(table->item(0, 3)->text()).canonicalFilePath(),
               QFileInfo(images + "/boot.img").canonicalFilePath());
      QCOMPARE(read(images + "/boot.img"), QByteArray(512, 'p'));
      QVERIFY(log.contains("[提取] boot.img... OK"));
      QVERIFY(log.contains("Payload解包成功！"));
      QVERIFY(log.contains("解包完成，文件保存在: " + images));
      QVERIFY(log.contains("正在解析分区文件..."));
      QVERIFY(log.contains("成功加载 1 个分区文件"));
      QCOMPARE(table->item(0, 0)->checkState(), Qt::Unchecked);
      QVERIFY(!log.contains("已停止/失败"));
      QVERIFY(window.grab().save(dir + "/payload-loaded.png"));
    }
    QCOMPARE(read(source), sourceBytes);
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(!DeviceOperationLease::owner());
    QVERIFY(window.close());
  }

void OugaTests::widgetRemotePayloadNoFullDownload_data() {
    QTest::addColumn<QString>("kind");
    QTest::newRow("direct") << QString("raw");
    QTest::newRow("stored-zip") << QString("stored");
    QTest::newRow("compressed-zip") << QString("compressed");
  }

void OugaTests::widgetRemotePayloadNoFullDownload() {
    QFETCH(QString, kind);
    QByteArray boot, vendor;
    const QByteArray payload = nativePayloadBytes(&boot, &vendor) +
                               QByteArray(4 * 1024 * 1024, 'x');
    PayloadRangeServer server(kind == "raw" ? payload :
        zipBytes("payload.bin", payload, kind == "compressed" ? 8 : 0));
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    const QString output = dir + "/output";
    QVERIFY(QDir().mkpath(output));
    window.findChild<QLineEdit *>("PayloadFilePathTextBox")->setText(server.url().toString());
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    folder->setText(output);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 3000);
    int dialogs = 0, ticks = 0;
    QTimer monitor;
    monitor.setInterval(1);
    connect(&monitor, &QTimer::timeout, &window, [&] {
      ++ticks;
      // A full-download save dialog or exe picker is a regression. Reject it
      // so the test fails instead of blocking on a human or downloading.
      if (auto dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
        ++dialogs;
        dialog->reject();
      }
    });
    monitor.start();
    window.findChild<QPushButton *>("UnpackPayloadButton")->click();
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 10000);
    QCOMPARE(dialogs, 0);
    QVERIFY(ticks > 0);
    QCOMPARE(server.missingRange, 0);
    QVERIFY(server.bytesSent < quint64(server.source.size()) / 2);
    const QString logs = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")->toPlainText();
    QVERIFY2(!logs.contains("SECRET"), logs.toUtf8().constData());
    QVERIFY(logs.contains("HTTP Range"));
    if (kind == "compressed") {
      QVERIFY(logs.contains("不会下载完整 ZIP"));
      QVERIFY(!QFileInfo::exists(output + "/images/boot.img"));
      QVERIFY(window.findChild<QProgressBar *>("FlashProgressBar")->value() < 100);
    } else {
      QVERIFY2(logs.contains("Payload解包成功！"), logs.toUtf8().constData());
      QCOMPARE(read(output + "/images/boot.img"), boot);
      QCOMPARE(read(output + "/images/vendor.img"), vendor);
      QCOMPARE(window.findChild<QProgressBar *>("FlashProgressBar")->value(), 100);
    }
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(window.close());
  }

void OugaTests::widgetStoredZipPayloadInPlace() {
    QSettings settings;
    const QVariant old7z = settings.value("Ouga/7z");
    const QVariant oldPayload = settings.value("Ouga/payload");
    const auto restore = qScopeGuard([&] {
      for (const auto &entry : {qMakePair(QString("Ouga/7z"), old7z),
                                qMakePair(QString("Ouga/payload"), oldPayload)}) {
        if (entry.second.isValid())
          settings.setValue(entry.first, entry.second);
        else
          settings.remove(entry.first);
      }
    });
    // Neither tool may run: a configured path that does not exist proves it.
    settings.setValue("Ouga/7z", dir + "/absent/7z.exe");
    settings.setValue("Ouga/payload", dir + "/absent/payload.exe");
    QByteArray boot, vendor;
    const QByteArray bytes = zipBytes("payload.bin", nativePayloadBytes(&boot, &vendor));
    const QString source = dir + "/输入/ota.zip", output = dir + "/输出";
    QVERIFY(QDir().mkpath(dir + "/输入"));
    QVERIFY(put(source, bytes));
    QVERIFY(QDir().mkpath(output));
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    window.findChild<QLineEdit *>("PayloadFilePathTextBox")->setText(source);
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    folder->setText(output);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    auto progress = window.findChild<QProgressBar *>("FlashProgressBar");
    QTRY_VERIFY(!window.isBusy());
    window.findChild<QPushButton *>("UnpackPayloadButton")->click();
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 20000);
    const QString log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")
                            ->toPlainText();
    QVERIFY2(log.contains("Payload解包成功！"), log.toUtf8().constData());
    QVERIFY(!log.contains("预解压"));
    QVERIFY(log.contains("发现 2 个分区: boot, vendor"));
    QVERIFY(log.contains("[提取] boot.img... OK"));
    QVERIFY(log.contains("[提取] vendor.img... OK"));
    QCOMPARE(progress->value(), 100);
    QCOMPARE(read(output + "/images/boot.img"), boot);
    QCOMPARE(read(output + "/images/vendor.img"), vendor);
    QVERIFY(QDir(output).entryList({"ouga-payload-source*"}, QDir::Dirs).isEmpty());
    QCOMPARE(window.findChild<QTableWidget *>("OugaPartitionTableDataGrid")->rowCount(), 2);
    QCOMPARE(read(source), bytes);
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(window.close());
  }

void OugaTests::widgetNativeZstdUnpackResponsive() {
    QSettings settings;
    const QStringList keys = {"Ouga/7z", "Ouga/payload"};
    QMap<QString, QVariant> previous;
    for (const auto &key : keys) {
      previous.insert(key, settings.value(key));
      settings.setValue(key, dir + "/absent/tool.exe");
    }
    const auto restoreSettings = qScopeGuard([&] {
      for (auto i = previous.cbegin(); i != previous.cend(); ++i)
        if (i.value().isValid()) settings.setValue(i.key(), i.value());
        else settings.remove(i.key());
    });
    const QByteArray part = nativeImage(2, 'z'), encoded = zstdCompressedBytes();
    QByteArray image, blob;
    QVector<NativeOp> operations;
    // Enough actual operations to expose a blocking decode loop in the GUI.
    for (int i = 0; i < 8192; ++i) {
      image += part;
      operations << NativeOp{14, quint64(i * 2), 2, encoded};
    }
    const QByteArray manifest = vi(3 << 3) + vi(4096) +
        nativePartition("system", image, operations, &blob);
    const QByteArray bytes = zipBytes("payload.bin", payloadContainer(manifest) + blob);
    const QString source = dir + "/输入 ZSTD/ota 包.zip", output = dir + "/输出";
    QVERIFY(QDir().mkpath(QFileInfo(source).absolutePath()));
    QVERIFY(put(source, bytes));
    QVERIFY(QDir().mkpath(output));
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    window.findChild<QLineEdit *>("PayloadFilePathTextBox")->setText(source);
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    folder->setText(output);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 20000);
    auto preparation = window.findChild<OugaPreparation *>();
    auto progress = window.findChild<QProgressBar *>("FlashProgressBar");
    QVERIFY(preparation && progress);
    QSignalSpy values(preparation, &OugaPreparation::payloadProgress);
    int unexpectedDialogs = 0, ticksWhileBusy = 0;
    qint64 maxGap = 0;
    QElapsedTimer clock;
    clock.start();
    QTimer heartbeat;
    heartbeat.setInterval(5);
    connect(&heartbeat, &QTimer::timeout, &window, [&] {
      const qint64 gap = clock.restart();
      if (window.isBusy()) {
        ++ticksWhileBusy;
        maxGap = qMax(maxGap, gap);
      }
      for (QWidget *widget : QApplication::topLevelWidgets())
        if (auto dialog = qobject_cast<QFileDialog *>(widget))
          if (dialog->isVisible()) {
            ++unexpectedDialogs;
            dialog->reject();
          }
    });
    bool capturedProgress = false;
    connect(preparation, &OugaPreparation::payloadProgress, &window, [&](int percent) {
      QCOMPARE(progress->value(), percent);
      if (!capturedProgress && percent >= 42 && percent < 100) {
        capturedProgress = true;
        QVERIFY(window.grab().save(dir + "/zstd-unpack-progress.png"));
      }
    });
    heartbeat.start();
    QElapsedTimer elapsed;
    elapsed.start();
    window.findChild<QPushButton *>("UnpackPayloadButton")->click();
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 30000);
    heartbeat.stop();
    const QString log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")
                            ->toPlainText();
    QVERIFY2(log.contains("Payload解包成功！"), qPrintable(log));
    QVERIFY(log.contains("发现 1 个分区: system"));
    QVERIFY(log.contains("[提取] system.img... OK"));
    QVERIFY(!log.contains("预解压"));
    QCOMPARE(unexpectedDialogs, 0);
    QVERIFY2(ticksWhileBusy >= 2, "UI heartbeat did not run during extraction");
    QVERIFY2(maxGap < 1000, qPrintable(QString("UI heartbeat gap: %1 ms").arg(maxGap)));
    QVERIFY(capturedProgress);
    QVERIFY(values.size() >= 3);
    for (int i = 1; i < values.size(); ++i)
      QVERIFY(values[i][0].toInt() > values[i - 1][0].toInt());
    QCOMPARE(progress->value(), 100);
    QCOMPARE(read(output + "/images/system.img"), image);
    QCOMPARE(OugaPackage::digest(output + "/images/system.img", nullptr), sha(image));
    QCOMPARE(read(source), bytes);
    QCOMPARE(window.findChild<QTableWidget *>("OugaPartitionTableDataGrid")->rowCount(), 1);
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(window.grab().save(dir + "/zstd-unpack-complete.png"));
    qInfo("ZSTD GUI fixture: elapsed=%lld ms, busy heartbeats=%d, max gap=%lld ms",
          elapsed.elapsed(), ticksWhileBusy, maxGap);
    QVERIFY(window.close());
  }

void OugaTests::widgetUnpackPreservesExistingImages_data() {
    QTest::addColumn<bool>("imagesDirectory");
    QTest::addColumn<bool>("zip");
    for (bool imagesDirectory : {false, true})
      for (bool zip : {false, true})
        QTest::newRow(qPrintable(QString("%1-%2")
            .arg(imagesDirectory ? "images" : "parent")
            .arg(zip ? "zip" : "payload"))) << imagesDirectory << zip;
  }

void OugaTests::widgetUnpackPreservesExistingImages() {
    QFETCH(bool, imagesDirectory);
    QFETCH(bool, zip);
    QByteArray boot, vendor;
    const QByteArray payload = nativePayloadBytes(&boot, &vendor);
    const QByteArray sourceBytes = zip ? zipBytes("payload.bin", payload) : payload;
    const QString sourceDirectory = dir + "/输入 包";
    const QString source = sourceDirectory + (zip ? "/ota.zip" : "/payload.bin");
    const QString output = dir + "/解包 输出", existing = output + "/images";
    QVERIFY(QDir().mkpath(sourceDirectory));
    QVERIFY(QDir().mkpath(existing));
    QVERIFY(put(source, sourceBytes));
    const QByteArray oldImage = nativeImage(1, 's');
    QVERIFY(put(existing + "/system.img", oldImage));
    QVERIFY(put(existing + "/.settings.json", "preserve settings"));
    QVERIFY(put(existing + "/vendor.img.partial", "preserve partial image"));
    const QStringList oldFiles = QDir(existing).entryList(
        QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    window.findChild<QLineEdit *>("PayloadFilePathTextBox")->setText(source);
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    folder->setText(imagesDirectory ? existing : output);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 20000);
    QString previous = existing;
    // A second click must choose a sibling, not overwrite or nest in the result.
    for (int attempt = 0; attempt < 2; ++attempt) {
      window.findChild<QPushButton *>("UnpackPayloadButton")->click();
      QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 20000);
      const QString log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")
                              ->toPlainText();
      QCOMPARE(log.count("Payload解包成功！"), attempt + 1);
      const QString actual = QDir::cleanPath(folder->text());
      QVERIFY2(actual != previous, qPrintable(actual));
      QCOMPARE(QFileInfo(actual).absolutePath(), QDir(output).absolutePath());
      QVERIFY2(QFileInfo(actual).fileName().startsWith("images-"), qPrintable(actual));
      QCOMPARE(read(actual + "/boot.img"), boot);
      QCOMPARE(read(actual + "/vendor.img"), vendor);
      QCOMPARE(read(existing + "/system.img"), oldImage);
      QCOMPARE(read(existing + "/.settings.json"), QByteArray("preserve settings"));
      QCOMPARE(read(existing + "/vendor.img.partial"), QByteArray("preserve partial image"));
      QCOMPARE(QDir(existing).entryList(
          QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System), oldFiles);
      QCOMPARE(window.findChild<QProgressBar *>("FlashProgressBar")->value(), 100);
      QCOMPARE(window.findChild<QTableWidget *>("OugaPartitionTableDataGrid")->rowCount(), 2);
      if (attempt)
        QCOMPARE(read(previous + "/boot.img"), boot);
      previous = actual;
    }
    const QString log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")
                            ->toPlainText();
    QVERIFY(log.contains("输出目录已有文件"));
    QCOMPARE(read(source), sourceBytes);
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(window.close());
  }

void OugaTests::widgetUnpackInsideSourceDirectory_data() {
    QTest::addColumn<bool>("zip");
    QTest::addColumn<int>("existing");
    QTest::addColumn<bool>("imagesDirectory");
    for (bool zip : {false, true})
      for (int existing : {0, 1, 2})
        for (bool imagesDirectory : {false, true})
          QTest::newRow(qPrintable(QString("%1-%2-%3")
              .arg(zip ? "zip" : "payload").arg(existing)
              .arg(imagesDirectory ? "images" : "parent")))
              << zip << existing << imagesDirectory;
  }

void OugaTests::widgetUnpackInsideSourceDirectory() {
    QFETCH(bool, zip);
    QFETCH(int, existing);
    QFETCH(bool, imagesDirectory);
    QByteArray boot, vendor;
    const QByteArray payload = nativePayloadBytes(&boot, &vendor);
    const QByteArray bytes = zip ? zipBytes("payload.bin", payload) : payload;
    const QString input = dir + "/中文 包目录";
    const QString source = input + (zip ? "/全量 包.zip" : "/payload.bin");
    const QString preferred = input + "/images";
    QVERIFY(QDir().mkpath(input));
    QVERIFY(put(source, bytes));
    if (existing || imagesDirectory)
      QVERIFY(QDir().mkpath(preferred));
    if (existing == 2) {
      QVERIFY(put(preferred + "/system.img", "existing image"));
      QVERIFY(put(preferred + "/vendor.img.partial", "existing partial"));
      QVERIFY(put(preferred + "/.settings.json", "existing settings"));
    }
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    window.findChild<QLineEdit *>("PayloadFilePathTextBox")->setText(source);
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    folder->setText(imagesDirectory ? preferred : input);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 20000);
    QString previous;
    for (int attempt = 0; attempt < 2; ++attempt) {
      window.findChild<QPushButton *>("UnpackPayloadButton")->click();
      QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 20000);
      const QString log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")
                              ->toPlainText();
      QVERIFY2(log.contains("Payload解包成功！"), qPrintable(log));
      const QString actual = folder->text();
      QCOMPARE(QFileInfo(actual).absolutePath(), input);
      if (!attempt && existing != 2)
        QCOMPARE(actual, preferred);
      else
        QVERIFY(QFileInfo(actual).fileName().startsWith("images-"));
      QVERIFY(actual != previous);
      QCOMPARE(read(actual + "/boot.img"), boot);
      QCOMPARE(read(actual + "/vendor.img"), vendor);
      QCOMPARE(window.findChild<QProgressBar *>("FlashProgressBar")->value(), 100);
      QCOMPARE(window.findChild<QTableWidget *>("OugaPartitionTableDataGrid")->rowCount(), 2);
      if (attempt) {
        QCOMPARE(read(previous + "/boot.img"), boot);
        QCOMPARE(read(previous + "/vendor.img"), vendor);
      }
      previous = actual;
    }
    QCOMPARE(read(source), bytes);
    if (existing == 2) {
      QCOMPARE(read(preferred + "/system.img"), QByteArray("existing image"));
      QCOMPARE(read(preferred + "/vendor.img.partial"), QByteArray("existing partial"));
      QCOMPARE(read(preferred + "/.settings.json"), QByteArray("existing settings"));
      QVERIFY(!QFileInfo::exists(preferred + "/boot.img"));
    }
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(window.close());
  }

void OugaTests::widgetUnpackKeepsUnsafeOutputBlocked() {
    QByteArray boot, vendor;
    const QByteArray bytes = nativePayloadBytes(&boot, &vendor);
    const QString input = dir + "/input", source = input + "/payload.bin";
    const QString output = input;
    QVERIFY(QDir().mkpath(input));
    QVERIFY(put(source, bytes));
    const QString preferred = output + "/images";
    QVERIFY(put(preferred, "not a directory"));
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    window.findChild<QLineEdit *>("PayloadFilePathTextBox")->setText(source);
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    folder->setText(output);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 20000);
    window.findChild<QPushButton *>("UnpackPayloadButton")->click();
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 20000);
    const QString log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox")
                            ->toPlainText();
    QVERIFY2(log.contains("输出") && log.contains("已停止/失败"), qPrintable(log));
    QVERIFY(!log.contains("Payload解包成功！"));
    QCOMPARE(folder->text(), output);
    QCOMPARE(read(source), bytes);
    QCOMPARE(read(preferred), QByteArray("not a directory"));
    QVERIFY(QDir(output).entryList({"images-*"}, QDir::Dirs).isEmpty());
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(window.close());
  }

void OugaTests::preparationOutputGuards_data() {
    QTest::addColumn<int>("kind");
    QTest::newRow("payload-output-is-source-parent") << 0;
    QTest::newRow("payload-output-is-source-file") << 1;
    QTest::newRow("payload-output-occupied") << 2;
    QTest::newRow("super-output-inside-input") << 3;
    QTest::newRow("super-output-is-input") << 4;
  }

void OugaTests::preparationOutputGuards() {
    QFETCH(int, kind);
    const QString input = dir + "/input";
    const QString source = input + "/payload.bin";
    QByteArray boot, vendor;
    const QByteArray bytes = nativePayloadBytes(&boot, &vendor);
    QVERIFY(QDir().mkpath(input));
    QVERIFY(put(source, bytes));
    const QString output = kind == 0 || kind == 4 ? input
                         : kind == 1 ? source : input + "/images";
    if (kind == 2) {
      QVERIFY(QDir().mkpath(output));
      QVERIFY(put(output + "/.keep", "keep"));
    }
    OugaPreparation prep;
    QSignalSpy done(&prep, &OugaPreparation::finished),
        ready(&prep, &OugaPreparation::prepared);
    if (kind >= 3)
      prep.makeSuper(QString(), input, output);
    else
      prep.payload(QString(), source, output);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
    QVERIFY(!done[0][0].toBool());
    QVERIFY2(done[0][1].toString().contains("输出"),
             qPrintable(done[0][1].toString()));
    QCOMPARE(ready.count(), 0);
    QCOMPARE(read(source), bytes);
    if (kind == 2)
      QCOMPARE(read(output + "/.keep"), QByteArray("keep"));
    else if (kind == 3)
      QVERIFY(!QFileInfo::exists(output));
    QVERIFY(!QFileInfo::exists(output + "/boot.img"));
  }

void OugaTests::widgetPayloadInspectionCanBeStopped_data() {
    QTest::addColumn<bool>("manifestStage");
    QTest::newRow("metadata-read") << false;
    QTest::newRow("manifest-read") << true;
  }

void OugaTests::widgetPayloadInspectionCanBeStopped() {
    QFETCH(bool, manifestStage);
    QByteArray boot, vendor;
    const QString source = dir + "/payload.bin", output = dir + "/output";
    QVERIFY(put(source, nativePayloadBytes(&boot, &vendor)));
    QVERIFY(QDir().mkpath(output));
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    auto preparation = window.findChild<OugaPreparation *>();
    QSignalSpy ready(preparation, &OugaPreparation::prepared);
    window.findChild<QLineEdit *>("PayloadFilePathTextBox")->setText(source);
    auto folder = window.findChild<QLineEdit *>("FolderPathTextBox");
    folder->setText(output);
    QVERIFY(QMetaObject::invokeMethod(folder, "editingFinished"));
    QTRY_VERIFY(!window.isBusy());
    ready.clear();
    bool stopScheduled = false, stopIssued = false;
    auto stopInspection = [&] {
      QVERIFY(window.isBusy());
      QVERIFY(!preparation->busy());
      window.findChild<QPushButton *>("OugaFlashStopPanel")->click();
      QVERIFY(window.isBusy()); // keep the worker's owner alive until completion
      stopIssued = true;
    };
    if (manifestStage) {
      auto log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox");
      connect(log, &QPlainTextEdit::textChanged, &window, [&, log] {
        if (!stopScheduled && log->toPlainText().contains("输出目录:")) {
          stopScheduled = true;
          // This runs after runPayload has launched manifest inspection but
          // before its completion callback. Preserve coverage of that stage.
          QTimer::singleShot(0, &window, stopInspection);
        }
      });
    }
    window.findChild<QPushButton *>("UnpackPayloadButton")->click();
    QVERIFY(window.isBusy());
    QVERIFY(!preparation->busy());
    if (!manifestStage)
      stopInspection();
    QTRY_VERIFY_WITH_TIMEOUT(!window.isBusy(), 20000);
    QVERIFY(stopIssued);
    QCOMPARE(ready.count(), 0);
    QVERIFY(!QFileInfo::exists(output + "/images/boot.img"));
    QVERIFY(!QFileInfo::exists(output + "/images/vendor.img"));
    QVERIFY(runner.trace.isEmpty());
    QVERIFY(window.close());
  }

void OugaTests::widgetPayloadPartitionLog() {
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    auto preparation = window.findChild<OugaPreparation *>();
    auto log = window.findChild<QPlainTextEdit *>("OugaFlashLogTextBox");
    QVERIFY(preparation && log);
    preparation->payloadPartitionStarted("boot");
    preparation->payloadPartitionStarted("vendor");
    preparation->payloadPartitionStarted("boot"); // repeated terminal frames
    preparation->payloadPartitionFinished("boot", true);
    preparation->payloadPartitionStarted("system");
    preparation->payloadPartitionFinished("system", true);
    preparation->payloadPartitionFinished("vendor", false);
    const QString text = log->toPlainText();
    QCOMPARE(text.count("[提取] boot.img... OK"), 1);
    QCOMPARE(text.count("[提取] vendor.img... 失败"), 1);
    QCOMPARE(text.count("[提取] system.img... OK"), 1);
    QVERIFY(!text.contains("vendor.img... OK"));
    QVERIFY(!text.contains("OK OK"));
    QVERIFY(runner.trace.isEmpty());
  }

void OugaTests::widgetDropReferenceImage_data() {
    QTest::addColumn<QString>("extension");
    QTest::addColumn<bool>("afterSales");
    QTest::newRow("full-raw") << "raw" << false;
    QTest::newRow("full-iso") << "ISO" << false;
    QTest::newRow("after-sales-iso") << "iso" << true;
    QTest::newRow("full-sparse") << "SPARSE" << false;
    QTest::newRow("after-sales-raw") << "RAW" << true;
    QTest::newRow("after-sales-sparse") << "sparse" << true;
  }

void OugaTests::widgetDropReferenceImage() {
    QFETCH(QString, extension);
    QFETCH(bool, afterSales);
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    window.findChild<QCheckBox *>("AfterSalesPackageModeCheckBox")->setChecked(afterSales);
    const QString source = dir + "/boot." + extension;
    QVERIFY(put(source, extension.compare("sparse", Qt::CaseInsensitive) == 0
                            ? ::sparse() : QByteArray(512, 'b')));
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(source)});
    QDragEnterEvent drag(QPoint(30, 120), Qt::CopyAction, &mime, Qt::LeftButton,
                         Qt::NoModifier);
    QApplication::sendEvent(&window, &drag);
    QCOMPARE(drag.isAccepted(), afterSales);
    QDropEvent drop(QPointF(30, 120), Qt::CopyAction, &mime, Qt::LeftButton,
                    Qt::NoModifier);
    QApplication::sendEvent(&window, &drop);
    QVERIFY(!drop.isAccepted());
    QTRY_VERIFY(!window.isBusy());
    auto table = window.findChild<QTableWidget *>("OugaPartitionTableDataGrid");
    QCOMPARE(table->rowCount(), 0);
    QVERIFY(runner.trace.isEmpty());
  }

void OugaTests::widgetDropOnlyPrepares() {
    FakeRunner runner;
    OugaFlashWindow window(nullptr, &runner, dir + "/logs");
    window.show();
    const QString source = dir + "/payload.bin";
    QVERIFY(put(source, payloadBytes()));
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(source)});
    QDragEnterEvent drag(QPoint(30, 120), Qt::CopyAction, &mime, Qt::LeftButton,
                         Qt::NoModifier);
    QApplication::sendEvent(&window, &drag);
    QVERIFY(!drag.isAccepted());
    QDropEvent drop(QPointF(30, 120), Qt::CopyAction, &mime, Qt::LeftButton,
                    Qt::NoModifier);
    QApplication::sendEvent(&window, &drop);
    QVERIFY(!drop.isAccepted());
    QVERIFY(window.findChild<QLineEdit *>("PayloadFilePathTextBox")->text().isEmpty());
    QVERIFY(!window.isBusy());
    QVERIFY(runner.trace.isEmpty());
    QCOMPARE(window.findChild<QTableWidget *>("OugaPartitionTableDataGrid")
                 ->rowCount(),
             0);
  }
