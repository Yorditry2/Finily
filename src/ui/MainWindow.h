#pragma once

#include "core/Types.h"
#include "engine/UpdateManager.h"

#include <QMainWindow>
#include <QStringList>

#include <array>
#include <functional>
#include <future>

class QShortcut;
class QStackedWidget;
class QTimer;

namespace finily {

class TouchInput;
class WelcomeScreen;
class CanvasWidget;
class WacomPadListener;
class FloatingToolbar;
class HomeScreen;
class ConfirmDialog;
class NewBoardSheet;
class NewNotebookSheet;
class SplitDividerHandle;
class SplitOverlay;
class SplitMapPopover;
class EditorPagesPopover;
class EditorSettingsModal;
class SplitReferencePane;
class SplitSideHeader;

// Ventana principal nativa de Finily con dos páginas en un QStackedWidget:
// página 0 = HomeScreen (biblioteca de cuadernos), página 1 = contenedor del
// editor (CanvasWidget + FloatingToolbar como HERMANOS: los QTabletEvent
// ignorados por la barra propagan al contenedor y Qt genera los clics de mouse
// sintéticos que hacen funcionales los botones con lápiz). Coordina los
// atajos (acotados al editor), el Pad Wacom (solo en el editor) y el
// autoguardado.
class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    MainWindow();
    ~MainWindow() override;
    void showWelcome();

    // Abre un archivo recibido por CLI (.finily o .pdf) y va directo al editor;
    // si no hay archivo válido, arranca limpio en la pantalla de inicio.
    void openInitialFile(const QString& path);
    // Trae un cuaderno de fuera (ruta o permiso de Android) a la biblioteca y lo abre.
    void importNotebook(const QString& source);
    void applyImeBottomInset(int logicalPx);
    // Modo clase: muestra la hoja a los alumnos (al abrir una, si se está en la biblioteca) y no los corta al cambiar de hoja.
    void setClassMode(bool on);
#ifdef FINILY_DEV_SNAPSHOTS
    void snapshotSplit(const QString& path); // abre la vista dividida con ese archivo al lado
#endif

protected:
    void closeEvent(QCloseEvent* event) override;
#ifdef Q_OS_ANDROID
    void showEvent(QShowEvent* event) override;
#endif
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void setupEditorPage();
    void setupHomeConnections();
    void setupToolbarConnections();
    void setupUpdateCallbacks();
    QStringList saveAllDirtyTabsBeforeExit(); // nombres de los que no se pudieron guardar
#ifdef Q_OS_ANDROID
    void goBack();
    QPointer<WelcomeScreen> m_welcome;
    TouchInput* m_touchInput = nullptr;
#endif
    bool readyToExit();
    ConfirmDialog* confirmDialog();
    ConfirmDialog* m_confirm = nullptr;
    NewBoardSheet* m_boardSheet = nullptr; // las mismas del Inicio, encima de la clase
    NewNotebookSheet* m_notebookSheet = nullptr;
    bool m_closeWithoutSaving = false;
    bool m_classMode = false;
    bool m_audiencePending = false; // falta abrir una hoja que mostrar
    bool openInReusableOrNewTab(const std::function<bool()>& loader);
    void openHomeSettings();
    void launchNewDocument(const NewDocumentSpec& spec);
    void materializeEphemeralTabIfNeeded();
    void discardActiveEphemeralTab();
    bool isActiveTabEmptyEphemeral() const;
    void updateOpenTabsForPathMapping(const std::function<QString(const QString&)>& mapper);
    void closeOpenTabsMatching(const std::function<bool(const QString&)>& predicate);

    void installShortcuts();
    // Vista dividida (MainWindowSplit.cpp): un lienzo que se escribe y un lado de referencia ligero.
    // side: 0 = izquierda, 1 = derecha.
    void setupSplitView();
    void layoutSplit(const QRect& area);
    void toggleSplitView();
    void setSplitOpen(bool open);
    void refreshSplit();
    void updateSplitHeaders();
    bool isCanvasSide(int side) const { return (side == 1) == m_splitCanvasOnRight; }
    int splitTabIndex(int side) const;
    int splitPage(int side) const;
    void goToSplitPage(int side, int page);
    QRect splitSideRect(int side) const;
    void openPageInSplitView(int pageIndex);
    void showTabInSplit(int index, int page = -1);
    void putTabOnSide(int index, int side);
    void closeSplitSide(int side);
    void swapSplitSides();
    bool moveCanvasToOtherSide();
    void keepDocumentInSplit(const QString& tabId, int page);
    bool giveFileToActiveTab();
    void dropHiddenHistories();
    void dragSplitHandle(int x);
    void dragTab(int index, const QPoint& globalPos, bool dropped);
    void openDocumentInSplit(const QString& path);
    void pickSplitDocument(int side, const QRect& anchor);
    void pickOtherSplitDocument(int side, const QRect& anchor);
    void placeSplitHeaders();
    void openSplitMoreMenu(int side, const QRect& anchor);
    void openSplitPages(int side, const QRect& anchor);
    void loadPagesPopover(bool keep);
    void deletePagesFromPopover(const QVector<int>& pages);
    void openPopoverPageMenu(int page, const QPoint& globalPos);
    void openSplitMap(int side, const QRect& anchor);
    void rememberCanvasView();
    void mirrorCanvasMove();
    void sendCropToOtherSide();
    void sendSelectionToOtherSide();
    // Pestañas que salieron del lienzo con cambios: se guardan en otro hilo.
    void scheduleTabSave();
    void saveNextLeftTab();
    void finishTabSave();
    void flushLeftTabs();
    QString tabTitle(int index) const;
    bool tabHasPdf(int index) const;
    int tabIndexById(const QString& id) const;
    int tabIndexForDocumentPath(const QString& path) const;
    void reloadPadActions();
    void executeTabletAction(TabletAction action, const QPointF& screenPos = {});
    void onWacomPadButton(int buttonNumber);
    void layoutChildren();
    void updateWindowTitle();
    void showEditorPage();
    void createFromEditor(DocumentKind kind);
    void showHomePage();
    bool saveAndShowHome();
    void startUpdateInstall();
    bool launchInstaller(const QString& path);
    void syncActiveTabFromCanvas(bool leaving = false); // leaving: otro documento va a ocupar el lienzo
    void releaseActiveTabDuplicatePages();
    void syncTabBarUi();
    void switchToTab(int index);
    void openNewBlankTab();
    void exportCurrentPageImage();
    void closeTab(int index);
    bool openNotebookInTab(const QString& path, bool forceNewTab = false);
    void applyStartupPreference();

    QStackedWidget* m_stack = nullptr;
    QWidget* m_container = nullptr; // página 1: contenedor plano del editor
    HomeScreen* m_homeScreen = nullptr;
    CanvasWidget* m_canvas = nullptr;
    SplitDividerHandle* m_splitHandle = nullptr;
    SplitReferencePane* m_splitPane = nullptr;
    FloatingToolbar* m_toolbar = nullptr;
    bool m_splitActive = false;
    bool m_splitCanvasOnRight = false;
    double m_splitRatio = 0.50;
    QString m_splitTabId; // pestaña del lado de referencia (vacío = otra página del mismo documento)
    std::array<SplitSideHeader*, 2> m_splitHeaders{};
    SplitOverlay* m_splitOverlay = nullptr;
    EditorPagesPopover* m_pagesPopover = nullptr;
    int m_pagesShown = -1;
    EditorSettingsModal* m_homeSettings = nullptr; // los mismos Ajustes, abiertos desde Inicio
    int m_pagesSide = 0;
    SplitMapPopover* m_splitMap = nullptr;
    int m_splitMapSide = 0;
    int m_splitPickSide = -1;    // lado para el que se está eligiendo en la biblioteca
    int m_splitClosingSide = -1; // lado que se cierra si se suelta ahora el separador
    bool m_splitSync = false;    // mover los dos a la vez
    bool m_splitMirroring = false;
    bool m_splitMirrorQueued = false;
    double m_splitCarry = 0.0;
    int m_splitSeenPage = 0;
    uint64_t m_splitSeenEpoch = 0;
    Viewport m_splitSeenView;
    QTimer* m_tabSaveTimer = nullptr;
    std::future<bool> m_tabSave;
    QString m_tabSaveId;
    bool m_tabSaveFailed = false;
#ifdef Q_OS_WIN
    bool m_winResizeCursorActive = false;
#endif
    QVector<NotebookSession> m_tabs;
    int m_activeTab = 0;
    QString m_lastTabBarSig;
    QString m_lastWindowTitle;
    bool m_materializingEphemeral = false;
    UpdateManager* m_updater = nullptr;
    UpdateInfo m_availableUpdate;
    QString m_pendingInstallerPath;
    QShortcut* m_pagePrevAltShortcut = nullptr;
    QShortcut* m_pageNextAltShortcut = nullptr;
    std::array<TabletAction, 4> m_padActions{
        TabletAction::Undo, TabletAction::Redo, TabletAction::Lasso, TabletAction::LastWriteTool};
    WacomPadListener* m_padListener = nullptr;
    int m_imeLogicalInset = 0;
    QPointer<QWidget> m_imeShiftedPopover;
    QPoint m_imePopoverOrigPos;
};

} // namespace finily
