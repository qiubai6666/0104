#ifndef OUGA_TESTS_H
#define OUGA_TESTS_H

#include "fixtures/ouga-test-support.h"
using namespace OugaTestSupport;

class OugaTests : public QObject {
  Q_OBJECT
  QString dir;
  Partition image(const QString &name,
                  const QByteArray &bytes = QByteArray(512, 'p'));
  Partition miscImage();
  QVector<Partition> images();
  QVector<Partition> cowCapacityImages();
  Options options(FlashMode mode = FlashMode::Normal,
                  Platform platform = Platform::Qualcomm);
  Device standardFbdDevice(Platform platform, const QString &slot,
                           int modemLayout);
  QVector<Partition> standardFbdImages(const QString &slot, int modemLayout);
  QStringList standardFbdCommands(FlashMode mode, Platform platform,
                                  const QString &slot, int modemLayout,
                                  bool clearData, bool autoReboot);
  void configure(OugaFlashService &s);
private slots:
  void decorativeTimersFollowVisibility();
  void referenceFullSlotResolution_data();
  void referenceFullSlotResolution();
  void referenceWidgetSlotRefresh_data();
  void referenceWidgetSlotRefresh();
  void referenceSaleSlotRefresh_data();
  void referenceSaleSlotRefresh();
  void referenceSparseTransfer();
  void referenceAbMissingSide();
  void referenceSaleLiteralNamesAndRescan();
  void referencePostActions_data();
  void referencePostActions();
  void referenceLogicalCreateSize_data();
  void referenceLogicalCreateSize();
  void referencePostActionsExecution_data();
  void referencePostActionsExecution();
  void referenceLatePostActions_data();
  void referenceLatePostActions();
  void referenceCowCleanup_data();
  void referenceCowCleanup();
  void referenceRebuildCowOrder_data();
  void referenceRebuildCowOrder();
  void referenceRebuildIncompleteTable_data();
  void referenceRebuildIncompleteTable();
  void referenceRebuildDeleteResults_data();
  void referenceRebuildDeleteResults();
  void referenceSaleWidgetSources_data();
  void referenceSaleWidgetSources();
  void referenceUncheckedSuper_data();
  void referenceUncheckedSuper();
  void referenceSaleCleanupFailures_data();
  void referenceSaleCleanupFailures();
  void referenceSalePostModeFailure_data();
  void referenceSalePostModeFailure();
  void referenceWriteProgress_data();
  void referenceWriteProgress();
  void referenceCriticalTargets_data();
  void referenceCriticalTargets();
  void referenceCriticalExecution_data();
  void referenceCriticalExecution();
  void referenceSaleFreshTable_data();
  void referenceSaleFreshTable();
  void referenceSaleSlotFailureContinues();
  void referenceSaleSlotNames();
  void referenceSaleMissingCritical();
  void referenceSaleModemFailure_data();
  void referenceSaleModemFailure();
  void frpReferencePolicy_data();
  void frpReferencePolicy();
  void frpPreflight_data();
  void frpPreflight();
  void frpFailureStops_data();
  void frpFailureStops();
  void initTestCase();
  void init();
  void cleanup();
  void fastbootLeaseRejectsUnsafeHandoff();
  void lateExternalCommandStopsNextFastboot();
  void nativeTransportStopsQueryChain_data();
  void nativeTransportStopsQueryChain();
  void nativeTransportStopsContinueOnFailure_data();
  void nativeTransportStopsContinueOnFailure();
  void payloadDeviceModel_data();
  void payloadDeviceModel();
  void payloadDeviceModelDoesNotReadDirectory();
  void widgetPayloadModelWarning_data();
  void widgetPayloadModelWarning();
  void sparse_data();
  void sparse();
  void imageCandidates_data();
  void imageCandidates();
  void scanBoundaries();
  void scanWithoutHashThenHashSelected();
  void referenceImageFormats_data();
  void referenceImageFormats();
  void referenceHiddenImages_data();
  void referenceHiddenImages();
  void referenceImageFormatBoundaries();
  void referenceSaleLoaderPriority();
  void parallelScanKeepsHashesAndOrder();
  void payloadExcludedImageStillVerified_data();
  void payloadExcludedImageStillVerified();
  void rawprogram_data();
  void rawprogram();
  void traversalAndAmbiguity();
  void archive_data();
  void archive();
  void independentSparseConversion();
  void payloadAndArb();
  void payloadClassification_data();
  void payloadClassification();
  void superDefinition();
  // Independent oracle: SMT/Violet SuperMaker skips the implicit default
  // group, resolves group_name -> group -> default, and strips IMAGES only
  // when the normal image path is missing.
  void referenceSuperGroups_data();
  void referenceSuperGroups();
  void referenceSuperPaths_data();
  void referenceSuperPaths();
  void referenceSuperNative_data();
  void referenceSuperNative();
  void sequences_data();
  void sequences();
  void targetRouting_data();
  void targetRouting();
  void sharedRules();
  void snapshotRules();
  void deterministicOrderAndProgress();
  void abStagedSequence_data();
  void abStagedSequence();
  void referenceAbRebuildOrder_data();
  void referenceAbRebuildOrder();
  void abPrewriteBoundary_data();
  void abPrewriteBoundary();
  void abSuccessfulExecution_data();
  void abSuccessfulExecution();
  void forceMtkModemLast();
  void cowCapacitySequence_data();
  void cowCapacitySequence();
  void cowCapacityGuards_data();
  void cowCapacityGuards();
  void cowCapacityExecution_data();
  void cowCapacityExecution();
  void planOverflow_data();
  void planOverflow();
  void internalModeGuards();
  void guardrails();
  void slotlessModem();
  void safeDeleteFailure_data();
  void safeDeleteFailure();
  void executionFailure_data();
  void executionFailure();
  void formatDependencies_data();
  void formatDependencies();
  void streamedOutput_data();
  void streamedOutput();
  void stableProbeIgnoresTableChanges();
  void referenceInitialDeviceWait_data();
  void referenceInitialDeviceWait();
  void manualWaitResumeDevice();
  void manualWaitResumeStable();
  void manualWaitStopWhilePaused();
  void referencePreparationQueries_data();
  void referencePreparationQueries();
  void referenceTransitionDoesNotRevalidateIdentity();
  void referenceConnectionStability_data();
  void referenceConnectionStability();
  void changedSlotPropertyDoesNotStopBeforeWrite();
  void stopDuringAsyncVerification();
  void changedImageBetweenWrites();
  void logSaveFailurePreservesFlashResult();

  void successfulExecutionAndLogs();
  void forcePrewriteFailure();
  void stopAndLease();
  void afterSuperCheckpoint();
  void standardFbdSequence_data();
  void standardFbdSequence();
  void standardFbdExecution_data();
  void standardFbdExecution();
  void manualWaitResumeMidFlash_data();
  void manualWaitResumeMidFlash();
  void standardFbdFailureBoundary_data();
  void standardFbdFailureBoundary();
private:
  // Independent reference order: do not derive this oracle from production helpers.
  QStringList criticalImages(Platform platform);
  QVector<Partition> repairImages(Platform platform);
  Device repairDevice(Platform platform, const QString &start, int layout);
  QStringList repairCommands(Platform platform, int);
  QStringList repairTrace(const FakeRunner &runner);
  Device afterSalesDevice(Platform platform, const QString &start,
                          int largerSlot, bool slotless);
  QVector<Partition> afterSalesImages(Platform platform);
  QStringList afterSalesCommands(Platform platform, const QString &finalSlot,
                                 bool slotless, bool clear, bool reboot);
private slots:
  void referenceRepairSources_data();
  void referenceRepairSources();
  void referenceIndependentDeviceGates_data();
  void referenceIndependentDeviceGates();
  void repairFastbootdSequence_data();
  void repairFastbootdSequence();
  void repairFastbootdExecution_data();
  void repairFastbootdExecution();
  void repairFastbootdPreflight_data();
  void repairFastbootdPreflight();
  void repairFastbootdFailureBoundary_data();
  void repairFastbootdFailureBoundary();
  void afterSalesBootloaderSequence_data();
  void afterSalesBootloaderSequence();
  void afterSalesBootloaderPreflight_data();
  void afterSalesBootloaderPreflight();
  void afterSalesBootloaderExecution_data();
  void afterSalesBootloaderExecution();
  void afterSalesBootloaderFailureBoundary_data();
  void afterSalesBootloaderFailureBoundary();
  void afterSalesTailUsesVerifiedTargets_data();
  void afterSalesTailUsesVerifiedTargets();
  void afterSuperReconfirmationAndResume();
  void payloadFailureNeverPrepared();
  void payloadPreparationClassification_data();
  void payloadPreparationClassification();
  void nativePayloadExtraction_data();
  void nativePayloadExtraction();
  void nativePayloadRejectsTamperedData();
  void nativePayloadRepeatedOperations_data();
  void nativePayloadRepeatedOperations();
  void nativePayloadReusesWorkers();
#ifdef Q_OS_WIN
  // A scanner or filter driver can hold a just-closed source for a moment; the
  // extractor must retry the read-only open instead of failing the partition.
  void nativePayloadRetriesLockedSource();
  // A permanently locked source is a real failure, reported against the source
  // handle instead of being mistaken for corrupt output or a bad digest.
  void nativePayloadReportsLockedSource();
#endif
  void nativePayloadXzBounds_data();
  void nativePayloadXzBounds();
  void nativePayloadZstdExtraction_data();
  void nativePayloadZstdExtraction();
  void nativePayloadZstdBounds_data();
  void nativePayloadZstdBounds();
  void nativePayloadZstdTamperedData();
  void nativePayloadRejectsWrongPartitionHash_data();
  void nativePayloadRejectsWrongPartitionHash();
  void nativePayloadValidatesWrittenBytes_data();
  void nativePayloadValidatesWrittenBytes();
  void nativePayloadEligibility();
  void remotePayloadRequestPolicy();

  void remotePayloadRange_data();
  void remotePayloadRange();

  void widgetRemoteShortcutPartition_data();
  void widgetRemoteShortcutPartition();

  void payloadZipLateHeaderAndBounds();

  void payloadZipLocation();
  void zipArchiveListsAndExtracts();
  void zipArchiveRejectsUnsafeNames_data();
  void zipArchiveRejectsUnsafeNames();
  void zipArchiveRejectsBadCrc();
  void zipArchiveRejectsUnsupportedMethod();
  void zipArchiveListsZip64Entry();
  void nativePayloadCancel();
  void missingPreparationTools();
  void superBoundaries_data();
  void superBoundaries();
  void readOnlyQueryDeadline();
  void runnerOutputEncoding();
  void referenceUnlockFallback_data();
  void referenceUnlockFallback();
  void referenceBooleanAndPlatformParsing();
  void referencePartitionTableRead_data();
  void referencePartitionTableRead();
  void writeIgnoresReadDeadline();
  void referenceRebootRunnerPolicy_data();
  void referenceRebootRunnerPolicy();
  void referenceRebootServicePolicy_data();
  void referenceRebootServicePolicy();
  void noWipeAfterFailure();
  void leaseOwnerLifecycle();
  void widgetIndependentTaskbarWindow();
  void widgetLauncherLifetime();
  void widgetDefaultGeometryAndCentering_data();
  void widgetDefaultGeometryAndCentering();
  void widgetCompactLayout_data();
  void widgetCompactLayout();
  void widgetIsInert();
  void widgetTableAndPageCache();
  void widgetOutputDirectoryWaitsForPayload_data();
  void widgetOutputDirectoryWaitsForPayload();
  void widgetOutputClearsPreviousImages();
  void widgetOutputStillValidatesCandidates_data();
  void widgetOutputStillValidatesCandidates();
  void widgetSaleFolderDrop_data();
  void widgetSaleFolderDrop();
  void widgetSalesEmptyDirectoryLoadsNoImages();
  void widgetZipPayloadPreparation_data();
  void widgetZipPayloadPreparation();
  void widgetRemotePayloadNoFullDownload_data();
  void widgetRemotePayloadNoFullDownload();

  void widgetStoredZipPayloadInPlace();
  void widgetNativeZstdUnpackResponsive();
  void widgetUnpackPreservesExistingImages_data();
  void widgetUnpackPreservesExistingImages();
  void widgetUnpackInsideSourceDirectory_data();
  void widgetUnpackInsideSourceDirectory();
  void widgetUnpackKeepsUnsafeOutputBlocked();
  void preparationOutputGuards_data();
  void preparationOutputGuards();
  void widgetPayloadInspectionCanBeStopped_data();
  void widgetPayloadInspectionCanBeStopped();
  void widgetPayloadPartitionLog();
  void widgetDropReferenceImage_data();
  void widgetDropReferenceImage();
  void widgetDropOnlyPrepares();
  void referenceProcessorGate_data();
  void referenceEarlyAuxiliaryCheck_data();
  void referenceEarlyAuxiliaryCheck();
  void referenceFlashProgressReset_data();
  void referenceFlashProgressReset();
  void referenceFlashProgressUsesTransferBytes();
  void referenceRepairWidgetLogs_data();
  void referenceRepairWidgetLogs();
  void referenceProcessorGate();
  void referenceSourcePreflight_data();
  void referenceSourcePreflight();
  void widgetStartWorkflow_data();
  void referenceWidgetDeviceWait_data();
  void referenceFullSessionLifecycle_data();
  void referenceFullSessionLifecycle();
  void referenceWidgetDeviceWait();
  void manualWaitResumeDialog();
  void widgetStartWorkflow();
  void widgetStopDuringPrompt_data();
  void widgetStopDuringPrompt();
  void widgetStopAndCloseBoundary();
  void widgetExistingOperationBlocksStart();
  void widgetRescueSelectionLifetime_data();
  void widgetRescueSelectionLifetime();
  void archivePayloadOnly_data();
  void archivePayloadOnly();
  void archiveProgress_data();
  void archiveProgress();
  void payloadProgress_data();
  void payloadProgress();
  void archiveProgressResetsBetweenRuns();
  void authorizedAdbDiscoveryAndRead();
};

#endif
