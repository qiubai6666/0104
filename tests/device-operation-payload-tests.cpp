#include "device-operation-tests.h"

using namespace DeviceOperationTestSupport;

void DeviceOperationTests::payloadShortcutHasNoBootFilters()
{
    PayloadWindow window;
    // 2026-10 需求：boot / init_boot 复选（支持双选）+ 自定义分区名，默认不勾选。
    auto *boot = window.findChild<QCheckBox *>(QStringLiteral("PayloadBootCheck"));
    auto *initBoot = window.findChild<QCheckBox *>(QStringLiteral("PayloadInitBootCheck"));
    QVERIFY(boot);
    QVERIFY(initBoot);
    QVERIFY(!boot->isChecked());
    QVERIFY(!initBoot->isChecked());
    QVERIFY(window.findChild<QLineEdit *>(QStringLiteral("PayloadCustomPartitionsEdit")));
    bool describesOutput = false;
    for (auto label : window.findChildren<QLabel *>())
        describesOutput |= label->text().contains(QStringLiteral("输出路径"));
    QVERIFY(describesOutput);
}

void DeviceOperationTests::payloadExtractionKeepsOldImageOnFailure()
{
    QTemporaryDir output;
    QVERIFY(output.isValid());
    PayloadWindow::setOutputRootForTest(output.path());
    const QByteArray image = payloadTestImage();
    QVERIFY(putFile(fixturePath + "/expected-boot.img", image));
    QVERIFY(putFile(fixturePath + "/payload.bin", payloadWithImage("boot", image)));
    const QByteArray old = QByteArrayLiteral("old-boot-image");
    QVERIFY(putFile(output.path() + "/boot.img", old));
    QVERIFY(putFile(output.path() + "/boot.img.partial", "old-partial"));
    QVERIFY(putFile(fixturePath + "/payload-behavior.txt", "fail"));

    PayloadWindow window;
    window.findChild<QLineEdit *>("PayloadUrlEdit")
        ->setText(fixturePath + "/payload.bin");
    window.findChild<QLineEdit *>("PayloadCustomPartitionsEdit")->setText("boot");
    auto *extract = window.findChild<QPushButton *>("PayloadExtractButton");
    QVERIFY(extract);
    extract->click();

    QTRY_VERIFY_WITH_TIMEOUT(extract->isEnabled(), 10000);
    QCOMPARE(readFile(output.path() + "/boot.img"), old);
    QCOMPARE(readFile(output.path() + "/boot.img.partial"), QByteArray("old-partial"));
    QVERIFY2(lastMessage.contains(QStringLiteral("退出码")) ||
                 lastMessage.contains(QStringLiteral("失败")),
             qPrintable(lastMessage));
    QVERIFY(QDir(output.path())
                .entryList({QStringLiteral(".payload-stage-*")},
                           QDir::Dirs | QDir::Hidden)
                .isEmpty());
}

void DeviceOperationTests::payloadExtractionReplacesVerifiedImage()
{
    QTemporaryDir output;
    QVERIFY(output.isValid());
    PayloadWindow::setOutputRootForTest(output.path());
    const QByteArray image = payloadTestImage();
    QVERIFY(putFile(fixturePath + "/expected-boot.img", image));
    QVERIFY(putFile(fixturePath + "/payload.bin", payloadWithImage("boot", image)));
    QVector<OugaPayloadEntry> entries;
    OugaPayloadLayout layout;
    bool delta = false;
    QString manifestError;
    QVERIFY2(OugaPackage::payloadManifest(fixturePath + "/payload.bin", &entries,
                                          &delta, &manifestError, &layout),
             qPrintable(manifestError));
    QCOMPARE(entries.size(), 1);
    QVERIFY(putFile(output.path() + "/boot.img", "old-boot-image"));

    PayloadWindow window;
    window.show();
    window.findChild<QLineEdit *>("PayloadUrlEdit")
        ->setText(fixturePath + "/payload.bin");
    window.findChild<QLineEdit *>("PayloadCustomPartitionsEdit")->setText("boot");
    auto *extract = window.findChild<QPushButton *>("PayloadExtractButton");
    QVERIFY(extract);
    QSignalSpy finished(&window, &QDialog::finished);
    extract->click();
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
    QCOMPARE(readFile(output.path() + "/boot.img"), image);
    QVERIFY(lastMessage.isEmpty());
}

void DeviceOperationTests::payloadExtractionRejectsHashMismatch()
{
    QTemporaryDir output;
    QVERIFY(output.isValid());
    PayloadWindow::setOutputRootForTest(output.path());
    const QByteArray image = payloadTestImage();
    QVERIFY(putFile(fixturePath + "/expected-boot.img", image));
    QVERIFY(putFile(fixturePath + "/payload.bin", payloadWithImage("boot", image)));
    const QByteArray old = QByteArrayLiteral("old-boot-image");
    QVERIFY(putFile(output.path() + "/boot.img", old));
    QVERIFY(putFile(fixturePath + "/payload-behavior.txt", "badhash"));

    PayloadWindow window;
    window.findChild<QLineEdit *>("PayloadUrlEdit")
        ->setText(fixturePath + "/payload.bin");
    window.findChild<QLineEdit *>("PayloadCustomPartitionsEdit")->setText("boot");
    auto *extract = window.findChild<QPushButton *>("PayloadExtractButton");
    QVERIFY(extract);
    extract->click();

    QTRY_VERIFY_WITH_TIMEOUT(extract->isEnabled(), 10000);
    QCOMPARE(readFile(output.path() + "/boot.img"), old);
    QVERIFY2(lastMessage.contains(QStringLiteral("校验失败")), qPrintable(lastMessage));
}

void DeviceOperationTests::payloadExtractionCancelsWithoutPublishing()
{
    QTemporaryDir output;
    QVERIFY(output.isValid());
    PayloadWindow::setOutputRootForTest(output.path());
    const QByteArray image = payloadTestImage();
    QVERIFY(putFile(fixturePath + "/expected-boot.img", image));
    QVERIFY(putFile(fixturePath + "/payload.bin", payloadWithImage("boot", image)));
    const QByteArray old = QByteArrayLiteral("old-boot-image");
    QVERIFY(putFile(output.path() + "/boot.img", old));
    QVERIFY(putFile(fixturePath + "/payload-behavior.txt", "hang"));

    PayloadWindow window;
    window.findChild<QLineEdit *>("PayloadUrlEdit")
        ->setText(fixturePath + "/payload.bin");
    window.findChild<QLineEdit *>("PayloadCustomPartitionsEdit")->setText("boot");
    auto *extract = window.findChild<QPushButton *>("PayloadExtractButton");
    auto *cancel = window.findChild<QPushButton *>("PayloadCancelButton");
    QVERIFY(extract);
    QVERIFY(cancel);
    extract->click();
    QTRY_VERIFY_WITH_TIMEOUT(!extract->isEnabled(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(audit().contains(QStringLiteral("payload-dumper-go")), 5000);
    // 提取工具仍在运行时，正式旧镜像不能被预先删除或截断。
    QCOMPARE(readFile(output.path() + "/boot.img"), old);
    cancel->click();

    QTRY_VERIFY_WITH_TIMEOUT(extract->isEnabled(), 10000);
    QCOMPARE(readFile(output.path() + "/boot.img"), old);
    QTRY_VERIFY_WITH_TIMEOUT(!ProcessManager::hasActiveDeviceProcesses(), 5000);
    QVERIFY(QDir(output.path())
                .entryList({QStringLiteral(".payload-stage-*")},
                           QDir::Dirs | QDir::Hidden)
                .isEmpty());
}

void DeviceOperationTests::payloadExtractionWarnsWhenSourceCannotBeVerified()
{
    QTemporaryDir output;
    QVERIFY(output.isValid());
    PayloadWindow::setOutputRootForTest(output.path());
    const QByteArray image = payloadTestImage();
    QVERIFY(putFile(fixturePath + "/expected-boot.img", image));
    QVERIFY(putFile(fixturePath + "/payload.bin", "not-a-payload"));
    QVERIFY(putFile(output.path() + "/boot.img", "old-boot-image"));

    PayloadWindow window;
    window.findChild<QLineEdit *>("PayloadUrlEdit")
        ->setText(fixturePath + "/payload.bin");
    window.findChild<QLineEdit *>("PayloadCustomPartitionsEdit")->setText("boot");
    auto *extract = window.findChild<QPushButton *>("PayloadExtractButton");
    QVERIFY(extract);
    QSignalSpy finished(&window, &QDialog::finished);
    extract->click();
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
    QCOMPARE(readFile(output.path() + "/boot.img"), image);
    QVERIFY2(lastMessage.contains(QStringLiteral("未能核验")), qPrintable(lastMessage));
}

void DeviceOperationTests::payloadExtractionRejectsMissingPartition()
{
    QTemporaryDir output;
    QVERIFY(output.isValid());
    PayloadWindow::setOutputRootForTest(output.path());
    const QByteArray image = payloadTestImage();
    QVERIFY(putFile(fixturePath + "/expected-boot.img", image));
    QVERIFY(putFile(fixturePath + "/payload.bin", payloadWithImage("boot", image)));
    const QByteArray old = QByteArrayLiteral("old-system-image");
    QVERIFY(putFile(output.path() + "/system.img", old));

    PayloadWindow window;
    window.findChild<QLineEdit *>("PayloadUrlEdit")
        ->setText(fixturePath + "/payload.bin");
    window.findChild<QLineEdit *>("PayloadCustomPartitionsEdit")->setText("system");
    auto *extract = window.findChild<QPushButton *>("PayloadExtractButton");
    QVERIFY(extract);
    extract->click();

    QTRY_VERIFY(lastMessage.contains(QStringLiteral("没有所请求的分区")));
    QCOMPARE(readFile(output.path() + "/system.img"), old);
    QVERIFY(!audit().contains(QStringLiteral("payload-dumper-go")));
}

void DeviceOperationTests::payloadRemoteExtractionReplacesVerifiedImage()
{
    QTemporaryDir output;
    QVERIFY(output.isValid());
    PayloadWindow::setOutputRootForTest(output.path());
    const QByteArray image = payloadTestImage();
    PayloadRangeServer server(payloadWithImage("boot", image));
    QVERIFY(putFile(output.path() + "/boot.img", "old-boot-image"));

    const QNetworkProxy previousProxy = QNetworkProxy::applicationProxy();
    struct ProxyRestore {
        QNetworkProxy proxy;
        ~ProxyRestore() { QNetworkProxy::setApplicationProxy(proxy); }
    } restore{previousProxy};
    QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::NoProxy));

    PayloadWindow window;
    window.show();
    window.findChild<QLineEdit *>("PayloadUrlEdit")->setText(server.url().toString());
    window.findChild<QLineEdit *>("PayloadCustomPartitionsEdit")->setText("boot");
    auto *extract = window.findChild<QPushButton *>("PayloadExtractButton");
    QVERIFY(extract);
    QSignalSpy finished(&window, &QDialog::finished);
    extract->click();
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 15000);
    QCOMPARE(readFile(output.path() + "/boot.img"), image);
    QVERIFY(lastMessage.isEmpty());
}

void DeviceOperationTests::payloadRemoteHashMismatchKeepsOldImage()
{
    QTemporaryDir output;
    QVERIFY(output.isValid());
    PayloadWindow::setOutputRootForTest(output.path());
    const QByteArray image = payloadTestImage();
    QByteArray payload = payloadWithImage("boot", image);
    QVERIFY(!payload.isEmpty());
    payload[payload.size() - 1] = char(payload.at(payload.size() - 1) ^ 0xff);
    PayloadRangeServer server(payload);
    const QByteArray old = QByteArrayLiteral("old-boot-image");
    QVERIFY(putFile(output.path() + "/boot.img", old));

    const QNetworkProxy previousProxy = QNetworkProxy::applicationProxy();
    struct ProxyRestore {
        QNetworkProxy proxy;
        ~ProxyRestore() { QNetworkProxy::setApplicationProxy(proxy); }
    } restore{previousProxy};
    QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::NoProxy));

    PayloadWindow window;
    window.findChild<QLineEdit *>("PayloadUrlEdit")->setText(server.url().toString());
    window.findChild<QLineEdit *>("PayloadCustomPartitionsEdit")->setText("boot");
    auto *extract = window.findChild<QPushButton *>("PayloadExtractButton");
    QVERIFY(extract);
    extract->click();
    QTRY_VERIFY_WITH_TIMEOUT(extract->isEnabled(), 15000);
    QCOMPARE(readFile(output.path() + "/boot.img"), old);
    QVERIFY2(lastMessage.contains(QStringLiteral("校验失败")), qPrintable(lastMessage));
}

void DeviceOperationTests::payloadZipModeSwitchesAndDownloads()
{
    QTemporaryDir output;
    QVERIFY(output.isValid());
    PayloadWindow::setOutputRootForTest(output.path());
    const QByteArray boot(64 * 1024, 'b');
    const QByteArray abl(4096, 'a');
    QVERIFY(putFile(fixturePath + "/ota.zip",
        storedZip({{QByteArray("boot.img"), boot},
                   {QByteArray("firmware-update/abl.elf"), abl}})));

    // 按控制中心抽屉的真实尺寸嵌入，核对列表在 296×452 面板内的排版。
    QWidget host;
    host.setFixedSize(UIHelper::ControlCenterWidth, UIHelper::ControlCenterHeight);
    auto *hostLayout = new QVBoxLayout(&host);
    hostLayout->setContentsMargins(0, 0, 0, 0);
    PayloadWindow window(&host);
    hostLayout->addWidget(&window, 1);
    host.show();
    window.findChild<QLineEdit *>("PayloadUrlEdit")->setText(fixturePath + "/ota.zip");
    auto *extract = window.findChild<QPushButton *>("PayloadExtractButton");
    QVERIFY(extract);
    extract->click();

    QTRY_COMPARE_WITH_TIMEOUT(extract->text(), QStringLiteral("开始下载"), 10000);
    QTRY_VERIFY(window.findChild<QPushButton *>("PayloadZipSelectAll")->isEnabled());
    auto *zipPanel = window.findChild<QWidget *>("PayloadZipPanel");
    QVERIFY(zipPanel && zipPanel->isVisible());
    QVERIFY(!extract->isEnabled());
    auto *list = window.findChild<QListView *>("PayloadZipList");
    QVERIFY(list);
    QCOMPARE(list->model()->rowCount(), 2);
    const QModelIndex second = list->model()->index(1, 0);
    QTRY_VERIFY(!list->visualRect(second).isEmpty());
    QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier, list->visualRect(second).center());
    QVERIFY(extract->isEnabled());
    QTest::qWait(30);
    const QString snapshotDir = qEnvironmentVariable("ORANGE_UI_SNAPSHOT_DIR");
    if (!snapshotDir.isEmpty()) {
        QVERIFY(QDir().mkpath(snapshotDir));
        QVERIFY(host.grab().save(snapshotDir + "/payload-zip-mode.png"));
    }
    QSignalSpy finished(&window, &QDialog::finished);
    extract->click();
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
    QCOMPARE(readFile(output.path() + "/firmware-update/abl.elf"), abl);
    QVERIFY(!QFile::exists(output.path() + "/boot.img"));
    QVERIFY(lastMessage.isEmpty());
}

void DeviceOperationTests::payloadRemoteZipModeListsEntries()
{
    QTemporaryDir output;
    QVERIFY(output.isValid());
    PayloadWindow::setOutputRootForTest(output.path());
    const QByteArray boot(2048, 'b');
    const QByteArray abl(1024, 'a');
    PayloadRangeServer server(storedZip(
        {{QByteArray("boot.img"), boot},
         {QByteArray("firmware-update/abl.elf"), abl}}));

    const QNetworkProxy previousProxy = QNetworkProxy::applicationProxy();
    struct ProxyRestore {
        QNetworkProxy proxy;
        ~ProxyRestore() { QNetworkProxy::setApplicationProxy(proxy); }
    } restore{previousProxy};
    QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::NoProxy));

    PayloadWindow window;
    window.show();
    window.findChild<QLineEdit *>("PayloadUrlEdit")->setText(server.url().toString());
    auto *extract = window.findChild<QPushButton *>("PayloadExtractButton");
    QVERIFY(extract);
    // No partition is selected: the first click probes the source and must
    // switch to the entry list instead of reporting a missing payload.
    extract->click();
    QTRY_COMPARE_WITH_TIMEOUT(extract->text(), QStringLiteral("开始下载"), 15000);
    QTRY_VERIFY(window.findChild<QPushButton *>("PayloadZipSelectAll")->isEnabled());
    QVERIFY(lastMessage.isEmpty());
    auto *list = window.findChild<QListView *>("PayloadZipList");
    QVERIFY(list);
    QCOMPARE(list->model()->rowCount(), 2);
    QTRY_VERIFY(!list->visualRect(list->model()->index(0, 0)).isEmpty());
    for (int row = 0; row < 2; ++row)
        QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier,
                          list->visualRect(list->model()->index(row, 0)).center());
    QVERIFY(extract->isEnabled());
    QSignalSpy finished(&window, &QDialog::finished);
    extract->click();
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 15000);
    QCOMPARE(readFile(output.path() + "/boot.img"), boot);
    QCOMPARE(readFile(output.path() + "/firmware-update/abl.elf"), abl);
    QVERIFY(lastMessage.isEmpty());
}

void DeviceOperationTests::payloadLocalProbeRemainsResponsiveAndCapturesInputs()
{
    QTemporaryDir output;
    QVERIFY(output.isValid());
    PayloadWindow::setOutputRootForTest(output.path());
    const QByteArray image = payloadTestImage();
    QVERIFY(putFile(fixturePath + "/expected-boot.img", image));
    QVERIFY(putFile(fixturePath + "/payload.bin", payloadWithImage("boot", image)));
    auto entered = QSharedPointer<std::atomic_int>::create(0);
    auto gate = QSharedPointer<QSemaphore>::create();
    PayloadWindow::setLocalProbeHookForTest([entered, gate] {
        entered->fetch_add(1);
        gate->tryAcquire(1, 5000);
    });
    const auto release = qScopeGuard([gate] {
        gate->release(10);
        PayloadWindow::setLocalProbeHookForTest({});
    });
    PayloadWindow window;
    window.show();
    window.findChild<QLineEdit *>("PayloadUrlEdit")->setText(fixturePath + "/payload.bin");
    auto *targets = window.findChild<QLineEdit *>("PayloadCustomPartitionsEdit");
    targets->setText("boot");
    auto *extract = window.findChild<QPushButton *>("PayloadExtractButton");
    int beats = 0;
    QTimer heartbeat;
    connect(&heartbeat, &QTimer::timeout, &window, [&] { ++beats; });
    heartbeat.start(1);
    QElapsedTimer clickTime;
    clickTime.start();
    extract->click();
    QVERIFY2(clickTime.elapsed() < 1000, "Local preflight blocked the click handler");
    QTRY_COMPARE(entered->load(), 1);
    QTRY_VERIFY(beats >= 2);
    QVERIFY(!extract->isEnabled());
    QVERIFY(QMetaObject::invokeMethod(&window, "onExtractClicked", Qt::DirectConnection));
    QCOMPARE(entered->load(), 1);
    targets->setText("vendor"); // An active task must retain its original selection.
    QSignalSpy finished(&window, &QDialog::finished);
    gate->release();
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
    QCOMPARE(readFile(output.path() + "/boot.img"), image);
    QVERIFY(!QFile::exists(output.path() + "/vendor.img"));
    QCOMPARE(entered->load(), 1);
    QVERIFY(lastMessage.isEmpty());
}

void DeviceOperationTests::payloadLocalProbeCancellation_data()
{
    QTest::addColumn<QString>("action");
    QTest::newRow("change-source") << QString("change-source");
    QTest::newRow("close") << QString("close");
    QTest::newRow("destroy") << QString("destroy");
}

void DeviceOperationTests::payloadLocalProbeCancellation()
{
    QFETCH(QString, action);
    QTemporaryDir output;
    QVERIFY(output.isValid());
    PayloadWindow::setOutputRootForTest(output.path());
    QVERIFY(putFile(fixturePath + "/payload.bin", payloadWithImage("boot", payloadTestImage())));
    QVERIFY(putFile(fixturePath + "/next.zip", storedZip({{"next.img", "next"}})));
    auto entered = QSharedPointer<std::atomic_bool>::create(false);
    auto gate = QSharedPointer<QSemaphore>::create();
    PayloadWindow::setLocalProbeHookForTest([entered, gate] {
        entered->store(true);
        gate->tryAcquire(1, 5000);
    });
    const auto release = qScopeGuard([gate] {
        gate->release(10);
        PayloadWindow::setLocalProbeHookForTest({});
    });
    std::unique_ptr<PayloadWindow> window(new PayloadWindow);
    window->show();
    auto *source = window->findChild<QLineEdit *>("PayloadUrlEdit");
    source->setText(fixturePath + "/payload.bin");
    window->findChild<QLineEdit *>("PayloadCustomPartitionsEdit")->setText("boot");
    auto *extract = window->findChild<QPushButton *>("PayloadExtractButton");
    extract->click();
    QTRY_VERIFY(entered->load());
    auto *watcher = window->findChild<QFutureWatcherBase *>();
    QVERIFY(watcher);
    const auto future = static_cast<QFutureWatcher<PayloadExtractionResult> *>(watcher)->future();
    if (action == "change-source") source->setText(fixturePath + "/next.zip");
    else if (action == "close") window->close();
    else window.reset();
    gate->release();
    QTRY_VERIFY_WITH_TIMEOUT(future.isFinished(), 5000);
    if (window) {
        QTRY_VERIFY(extract->isEnabled());
        QCOMPARE(window->findChild<QListView *>("PayloadZipList")->model()->rowCount(), 0);
        if (action == "close") QVERIFY(!window->isVisible());
    }
    QVERIFY(!audit().contains(QStringLiteral("payload-dumper-go")));
    QVERIFY(!QFile::exists(output.path() + "/boot.img"));
    QVERIFY(lastMessage.isEmpty());
    if (action == "change-source") {
        PayloadWindow::setLocalProbeHookForTest({});
        extract->click();
        QTRY_VERIFY(window->findChild<QPushButton *>("PayloadZipSelectAll")->isEnabled());
        auto *model = window->findChild<QListView *>("PayloadZipList")->model();
        QCOMPARE(model->rowCount(), 1);
        QCOMPARE(model->index(0, 0).data(Qt::AccessibleTextRole).toString(), QStringLiteral("next.img"));
    }
}

void DeviceOperationTests::payloadZipModelTracksSelection()
{
    PayloadZipModel model;
    QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
    OugaZipEntry first, second, empty;
    first.name = "firmware/boot.img"; first.uncompressed = 4096;
    second.name = "init_boot.img"; second.uncompressed = 2048;
    empty.name = "empty";
    model.setEntries({first, second, empty});
    QCOMPARE(model.rowCount(), 3);
    QCOMPARE(model.index(0).data(Qt::ToolTipRole).toString(), first.name);
    QCOMPARE(model.index(0).data(PayloadZipModel::DirectoryRole).toString(), QString("firmware/"));
    QCOMPARE(model.index(0).data(PayloadZipModel::SizeTextRole).toString(), QString("4.0 KB"));
    QSignalSpy changed(&model, &PayloadZipModel::selectionChanged);
    QVERIFY(model.setData(model.index(1), Qt::Checked, Qt::CheckStateRole));
    QCOMPARE(model.checkedCount(), 1); QCOMPARE(model.checkedBytes(), quint64(2048));
    QVERIFY(!model.setData(model.index(1), Qt::Checked, Qt::CheckStateRole));
    QCOMPARE(changed.size(), 1);
    model.setAllChecked(true);
    QCOMPARE(model.checkedCount(), 3); QCOMPARE(model.checkedBytes(), quint64(6144));
    QCOMPARE(model.checkedNames(), QStringList({first.name, second.name, empty.name}));
    QVERIFY(model.setData(model.index(0), Qt::Unchecked, Qt::CheckStateRole));
    QCOMPARE(model.checkedCount(), 2); QCOMPARE(model.checkedBytes(), quint64(2048));
    model.setAllChecked(false);
    QCOMPARE(model.checkedCount(), 0); QCOMPARE(model.checkedBytes(), quint64(0));
    QVERIFY(model.checkedNames().isEmpty());
    model.setAllChecked(true);
    first.name = "replacement.img"; first.uncompressed = 17;
    model.setEntries({first});
    QCOMPARE(model.rowCount(), 1); QCOMPARE(model.checkedCount(), 0);
    QCOMPARE(model.checkedBytes(), quint64(0));
    QCOMPARE(model.index(0).data().toString(), first.name);
    QVERIFY(!model.setData({}, Qt::Checked, Qt::CheckStateRole));
    model.setEntries({});
    model.setAllChecked(true);
    QCOMPARE(model.checkedCount(), 0);
}

void DeviceOperationTests::payloadLargeZipBuildYieldsAndPreservesSelection()
{
    constexpr int entryCount = 4096;
    QVector<QPair<QByteArray, QByteArray>> entries;
    for (int i = 0; i < entryCount; ++i)
        entries.append({QByteArray("folder/item-") + QByteArray::number(i) + ".img", "data"});
    QVERIFY(putFile(fixturePath + "/large.zip", storedZip(entries)));
    QWidget host;
    host.setFixedSize(UIHelper::ControlCenterWidth, UIHelper::ControlCenterHeight);
    auto *layout = new QVBoxLayout(&host);
    PayloadWindow window(&host);
    layout->addWidget(&window);
    host.show();
    auto *extract = window.findChild<QPushButton *>("PayloadExtractButton");
    auto *all = window.findChild<QPushButton *>("PayloadZipSelectAll");
    auto *clear = window.findChild<QPushButton *>("PayloadZipClear");
    auto *panel = window.findChild<QWidget *>("PayloadZipPanel");
    auto *list = window.findChild<QListView *>("PayloadZipList");
    QVERIFY(list);
    window.findChild<QLineEdit *>("PayloadUrlEdit")->setText(fixturePath + "/large.zip");
    bool inputDelivered = false;
    QTimer::singleShot(0, &window, [&] { inputDelivered = true; });
    extract->click();
    QTRY_VERIFY(inputDelivered);
    QTRY_VERIFY_WITH_TIMEOUT(panel->isVisible() && all->isEnabled(), 30000);
    QCOMPARE(list->model()->rowCount(), entryCount);
    QCOMPARE(window.findChildren<QWidget *>("PayloadZipRow").size(), 0);
    QVERIFY(list->uniformItemSizes());
    QVERIFY(!extract->isEnabled()); QVERIFY(!clear->isEnabled());
    all->click();
    QVERIFY(extract->isEnabled()); QVERIFY(clear->isEnabled());
    QVERIFY(window.findChild<QLabel *>("PayloadZipCount")->text().contains("4096"));
    QVERIFY(window.findChild<QLabel *>("PayloadZipTotal")->text().contains("16.0 KB"));
    const QModelIndex last = list->model()->index(entryCount - 1, 0);
    list->scrollTo(last);
    QTRY_VERIFY(list->viewport()->rect().contains(list->visualRect(last).center()));
    QCOMPARE(last.data(Qt::ToolTipRole).toString(), QString("folder/item-4095.img"));
    QTest::mouseClick(list->viewport(), Qt::RightButton, Qt::NoModifier, list->visualRect(last).center());
    QCOMPARE(last.data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
    QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier, list->visualRect(last).center());
    QCOMPARE(last.data(Qt::CheckStateRole).toInt(), int(Qt::Unchecked));
    QVERIFY(window.findChild<QLabel *>("PayloadZipCount")->text().contains("4095"));
    list->setCurrentIndex(last); list->setFocus();
    QTest::keyClick(list, Qt::Key_Space);
    QCOMPARE(last.data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
    clear->click();
    QVERIFY(!extract->isEnabled()); QVERIFY(!clear->isEnabled()); QVERIFY(all->isEnabled());
    window.findChild<QLineEdit *>("PayloadUrlEdit")->setText(fixturePath + "/next.zip");
    QCOMPARE(list->model()->rowCount(), 0);
    QVERIFY(!panel->isVisible());
}

void DeviceOperationTests::payloadZipBuildCancellation_data()
{
    QTest::addColumn<bool>("closeWindow");
    QTest::newRow("change-source") << false;
    QTest::newRow("close") << true;
}

void DeviceOperationTests::payloadZipBuildCancellation()
{
    QFETCH(bool, closeWindow);
    QVector<QPair<QByteArray, QByteArray>> entries;
    for (int i = 0; i < 4096; ++i)
        entries.append({QByteArray("item-") + QByteArray::number(i) + ".img", "data"});
    QVERIFY(putFile(fixturePath + "/large.zip", storedZip(entries)));
    auto entered = QSharedPointer<std::atomic_bool>::create(false);
    auto gate = QSharedPointer<QSemaphore>::create();
    PayloadWindow::setLocalProbeHookForTest([entered, gate] {
        entered->store(true); gate->tryAcquire(1, 5000);
    });
    const auto release = qScopeGuard([gate] {
        gate->release(10); PayloadWindow::setLocalProbeHookForTest({});
    });
    PayloadWindow window;
    window.show();
    auto *source = window.findChild<QLineEdit *>("PayloadUrlEdit");
    auto *list = window.findChild<QListView *>("PayloadZipList");
    auto *extract = window.findChild<QPushButton *>("PayloadExtractButton");
    source->setText(fixturePath + "/large.zip");
    extract->click();
    QTRY_VERIFY(entered->load());
    QVERIFY(!extract->isEnabled());
    QCOMPARE(list->model()->rowCount(), 0);
    if (closeWindow) window.close();
    else source->setText(fixturePath + "/another.zip");
    gate->release();
    QTRY_VERIFY(extract->isEnabled());
    QCOMPARE(list->model()->rowCount(), 0);
    QVERIFY(!window.findChild<QWidget *>("PayloadZipPanel")->isVisible());
    if (closeWindow) QVERIFY(!window.isVisible());
    QVERIFY(lastMessage.isEmpty());
}

void DeviceOperationTests::payloadWindowRendersNativeSurface()
{
    if (QGuiApplication::platformName() != QStringLiteral("windows")) {
        qInfo("Native rendering check runs only on the windows platform");
        return;
    }
    PayloadWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window, 5000));
    QTest::qWait(100);
    const QPixmap shot = window.grab();
    QVERIFY(!shot.isNull());
    QVERIFY2(shot.width() >= UIHelper::DrawerWidth,
             qPrintable(QString("Native payload width: %1").arg(shot.width())));
    QVERIFY(shot.height() >= 200);
    const QString directory = qEnvironmentVariable("ORANGE_UI_SNAPSHOT_DIR");
    if (!directory.isEmpty()) {
        QVERIFY(QDir().mkpath(directory));
        QVERIFY(shot.save(directory + "/payload-safety.png"));
    }
}
