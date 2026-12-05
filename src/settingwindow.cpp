#include <QNetworkRequest>
#include <QUrl>
#include <QGuiApplication>
#include <QMessageBox>
#include <QDir>
#include <QMenu>
#include <QColorDialog>
#include <QFontDialog>

#include "settingwindow.h"
#include "QtGui/qscreen.h"
#include "ui_settingwindow.h"
#include "settingmanager.h"
#include "imagemanager.h"
#include "streammanager.h"
#include "enterprise/slackchannelselectionwindow.h"
#include "enterprise/tootrainchannelsubscriptions.h"
#include "enterprise/tootrainenterpriseclient.h"
#include "enterprise/tootrainserver.h"

SettingWindow::SettingWindow(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::SettingWindow)
{
    ui->setupUi(this);
    this->setFixedSize(size());

    connect(ui->addAccountButton, &QAbstractButton::clicked, this, &SettingWindow::addAccountButtonClicked);
    connect(ui->deleteAccountButton, &QAbstractButton::clicked, this, &SettingWindow::deleteAccountButtonClicked);
    connect(ui->configButton, &QAbstractButton::clicked, this, &SettingWindow::configureButtonClicked);
    connect(ui->connectButton, &QAbstractButton::clicked, this, &SettingWindow::connectButtonClicked);
    connect(ui->accountTable, &QTableWidget::itemSelectionChanged, this, &SettingWindow::accountTableSelectionChanged);
    connect(ui->checkOrUpdateButton, &QAbstractButton::clicked, this, &SettingWindow::checkOrUpdateClicked);
    connect(&updateProcess, &QProcess::finished, this, &SettingWindow::updateFinished);
    connect(&updateProcess, &QProcess::errorOccurred, this, &SettingWindow::updateErrored);
    connect(&ImageManager::shared(), &ImageManager::imageFinishedDownloading, this, &SettingWindow::imageFinishedDownloading);
    // A Slack workspace changes under this window rather than in it: the
    // TootRain server lets one go, or takes its channels.
    connect(&TootRainEnterpriseClient::shared(), &TootRainEnterpriseClient::slackAccountsChanged, this, [this]() {
        loadAccounts();
        reloadAccountButtons();
    });
    connect(&TootRainChannelSubscriptions::shared(), &TootRainChannelSubscriptions::didChange, this, &SettingWindow::reloadAccountButtons);

    reloadUIFromSettings();
    reloadAccountButtons();

    connect(ui->showAvatarCheckBox, &QCheckBox::checkStateChanged, this, &SettingWindow::showAvatarCheckBoxChanged);
    connect(ui->textColorButton, &QAbstractButton::clicked, this, &SettingWindow::textColorButtonClicked);
    connect(ui->shadowColorButton, &QAbstractButton::clicked, this, &SettingWindow::shadowColorButtonClicked);
    connect(ui->fontButton, &QAbstractButton::clicked, this, &SettingWindow::fontButtonClicked);
    connect(ui->lengthLimitCheckBox, &QCheckBox::checkStateChanged, this, &SettingWindow::textLengthLimitCheckBoxChanged);
    connect(ui->lengthLimitSpinBox, &QSpinBox::valueChanged, this, &SettingWindow::textLengthLimitSpinnerChanged);
    connect(ui->speedSlider, &QSlider::valueChanged, this, &SettingWindow::speedSliderChanged);
    connect(ui->opacitySlider, &QSlider::valueChanged, this, &SettingWindow::opacitySliderChanged);
    connect(ui->hideUrlCheckbox, &QCheckBox::checkStateChanged, this, &SettingWindow::hideUrlCheckboxChanged);
    connect(ui->ignoreContentWarningCheckBox, &QCheckBox::checkStateChanged, this, &SettingWindow::ignoreContentWarningCheckboxChanged);

    connect(ui->screenComboBox, &QComboBox::currentIndexChanged, this, &SettingWindow::screenIndexChanged);

    checkForUpdate();
}

SettingWindow::~SettingWindow()
{
    delete ui;
}

void SettingWindow::loadAccounts() {
    auto selectedItems = ui->accountTable->selectedItems();
    int selectedIndex = selectedItems.isEmpty() ? -1 : selectedItems[0]->row();
    auto accounts = SettingManager::shared().getAccounts();

    loadingAccountAvatarUrls.clear();

    ui->accountTable->clearContents();
    ui->accountTable->setColumnCount(2);
    ui->accountTable->setRowCount(accounts.size());
    ui->accountTable->setColumnWidth(0, 290);
    ui->accountTable->setColumnWidth(1, 142);

    QList<QString> streamingAccountUuids = StreamManager::shared().streamingAccountUuids();

    int i = 0;
    for (auto account : accounts) {
        bool hasImage = ImageManager::shared().isReady(account->avatarUrl);
        QTableWidgetItem *avatarItem = NULL;
        if (TootRainEnterpriseClient::isAccountUsingTootRainServer(account)) {
            avatarItem = new QTableWidgetItem(QIcon(":/images/slack.png"), account->fullUsername());
        } else if (hasImage) {
            avatarItem = new QTableWidgetItem(QIcon(ImageManager::shared().pathForUrl(account->avatarUrl)), account->fullUsername());
        } else {
            avatarItem = new QTableWidgetItem("");
            ImageManager::shared().download(account->avatarUrl);
        }
        loadingAccountAvatarUrls.insert(account->avatarUrl);
        bool isStreaming = streamingAccountUuids.contains(account->uuid);
        ui->accountTable->setItem(i, 0, avatarItem);
        QString status = isStreaming ? tr("✅ Connected") : tr("Disconnected");
        if (TootRainEnterpriseClient::accountNeedsAuthentication(account)) {
            status = tr("Need authentication");
        }
        ui->accountTable->setItem(i, 1, new QTableWidgetItem(status));
        i++;
    }
    qDeleteAll(accounts);
    if (selectedIndex != -1) {
        if (selectedIndex < accounts.length()) {
            ui->accountTable->selectRow(selectedIndex);
        } else if (!accounts.isEmpty()) {
            ui->accountTable->selectRow(accounts.length() - 1);
        }
    }
}

void SettingWindow::loadScreens() {
    QScreen *selectedScreen = SettingManager::shared().getScreen();
    ui->screenComboBox->clear();
    auto screens = QGuiApplication::screens();
    int i = 0;
    int currentIndex = -1;
    for (auto screen : screens) {
        auto geometry = screen->geometry();
        ui->screenComboBox->addItem(
            screen->name() + " " + QString::number(geometry.width()) + "x" + QString::number(geometry.height()),
            i
            );
        if (screen == selectedScreen) {
            currentIndex = i;
        }
        i++;
    }
    if (currentIndex >= 0) {
        ui->screenComboBox->setCurrentIndex(currentIndex);
    } else {
        ui->screenComboBox->setCurrentIndex(0);
    }
}

void SettingWindow::reloadUIFromSettings() {
    disconnect(ui->screenComboBox, &QComboBox::currentIndexChanged, this, &SettingWindow::screenIndexChanged);

    loadAccounts();
    loadScreens();

    ui->showAvatarCheckBox->setCheckState(
        SettingManager::shared().showUserAvatar() ? Qt::CheckState::Checked : Qt::CheckState::Unchecked
        );
    QPalette textPalette;
    textPalette.setColor(QPalette::Window, SettingManager::shared().textColor());
    ui->textColorFrame->setAutoFillBackground(true);
    ui->textColorFrame->setPalette(textPalette);

    QPalette shadowPalette;
    shadowPalette.setColor(QPalette::Window, SettingManager::shared().shadowColor());
    ui->shadowColorFrame->setAutoFillBackground(true);
    ui->shadowColorFrame->setPalette(shadowPalette);

    QFont font = SettingManager::shared().font();
    ui->fontValueLabel->setText(font.family() + " " + QString::number(font.pointSize()) + "px");

    int textLengthLimit = SettingManager::shared().textLengthLimit();
    if (textLengthLimit <= 0) {
        ui->lengthLimitCheckBox->setCheckState(Qt::CheckState::Unchecked);
        ui->lengthLimitSpinBox->setEnabled(false);
    } else {
        ui->lengthLimitCheckBox->setCheckState(Qt::CheckState::Checked);
        ui->lengthLimitSpinBox->setValue(textLengthLimit);
        ui->lengthLimitSpinBox->setEnabled(true);
    }

    ui->speedSlider->setValue(20-SettingManager::shared().duration());
    ui->opacitySlider->setValue(SettingManager::shared().opacity() * 100);
    ui->hideUrlCheckbox->setCheckState(SettingManager::shared().hideUrl() ? Qt::CheckState::Checked : Qt::CheckState::Unchecked);
    ui->ignoreContentWarningCheckBox->setCheckState(SettingManager::shared().ignoreContentWarning() ? Qt::CheckState::Checked : Qt::CheckState::Unchecked);

    connect(ui->screenComboBox, &QComboBox::currentIndexChanged, this, &SettingWindow::screenIndexChanged);
}

void SettingWindow::reloadAccountButtons() {
    auto selectedItems = ui->accountTable->selectedItems();
    if (selectedItems.empty()) {
        ui->deleteAccountButton->setEnabled(false);
        ui->connectButton->setEnabled(false);
        ui->configButton->setEnabled(false);
        return;
    }
    int row = selectedItems[0]->row();
    auto accounts = SettingManager::shared().getAccounts();
    if (row < accounts.count()) {
        auto selectedAccount = accounts[row];
        // A Slack workspace the server has let go has nothing to connect to
        // until it is authorised again, and one whose channels are on their
        // way to the server is already doing what the button asks.
        bool needsAuthentication = TootRainEnterpriseClient::accountNeedsAuthentication(selectedAccount);
        bool isUpdatingChannels = TootRainEnterpriseClient::isAccountUsingTootRainServer(selectedAccount)
            && TootRainChannelSubscriptions::shared().isStating();
        ui->deleteAccountButton->setEnabled(true);
        ui->connectButton->setEnabled(!needsAuthentication && !isUpdatingChannels);
        ui->configButton->setEnabled(true);
        ui->configButton->setText(needsAuthentication ? tr("Re-authenticate") : tr("Configure..."));
        bool isConnected = StreamManager::shared().isAccountStreaming(selectedAccount);
        ui->connectButton->setText(isConnected ? tr("Disconnect") : tr("Connect"));
    }
    qDeleteAll(accounts);
}

void SettingWindow::addAccountButtonClicked() {
    QMenu menu = QMenu(this);
    QAction mastodonAction = QAction("Mastodon", this);
    connect(&mastodonAction, &QAction::triggered, this, &SettingWindow::loginToMastodon);
    menu.addAction(&mastodonAction);
    QAction misskeyAction = QAction("Misskey", this);
    connect(&misskeyAction, &QAction::triggered, this, &SettingWindow::loginToMisskey);
    menu.addAction(&misskeyAction);
    QAction slackAction = QAction("Slack", this);
    connect(&slackAction, &QAction::triggered, this, [this]() {
        loginToSlack();
    });
    // Only when the server offers it. Workspaces already added stay either way.
    if (TootRainServer::isSlackEnabled()) menu.addAction(&slackAction);
    menu.exec(ui->addAccountButton->cursor().pos());
}

void SettingWindow::deleteAccountButtonClicked() {
    auto selectedItems = ui->accountTable->selectedItems();
    if (selectedItems.empty()) return;
    auto accounts = SettingManager::shared().getAccounts();
    int selectedRow = selectedItems[0]->row();
    if (selectedRow < accounts.size()) {
        Account *account = accounts[selectedRow];
        auto answer = QMessageBox::question(this, "TootRain",
                                            tr("Remove %1?").arg(account->fullUsername()) + "\n\n"
                                                + tr("TootRain will stop showing comments from this account."),
                                            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer == QMessageBox::Yes) {
            if (auto slackAccount = qobject_cast<TootRainSlackAccount *>(account)) {
                slackAccount->remove();
            } else {
                SettingManager::shared().deleteAccountWithUuid(account->uuid);
            }
        }
    }
    qDeleteAll(accounts);
    accounts.clear();
    loadAccounts();
}

void SettingWindow::accountTableSelectionChanged() {
    reloadAccountButtons();
}

void SettingWindow::loginToMastodon(bool _checked) {
    this->mastodonOAuthWindow = new MastodonOauthWindow(this);
    connect(this->mastodonOAuthWindow, &QDialog::finished, this, &SettingWindow::mastodonAccountFinished);
    connect(this->mastodonOAuthWindow, &MastodonOauthWindow::authenticated, this, &SettingWindow::mastodonAccountAuthenticated);
    this->mastodonOAuthWindow->setWindowModality(Qt::WindowModality::WindowModal);
    this->mastodonOAuthWindow->show();
}

void SettingWindow::loginToMisskey(bool _checked) {
    this->misskeyAuthWindow = new MisskeyAuthWindow(this);
    connect(this->misskeyAuthWindow, &QDialog::finished, this, &SettingWindow::misskeyAccountFinished);
    connect(this->misskeyAuthWindow, &MisskeyAuthWindow::authenticated, this, &SettingWindow::misskeyAccountAuthenticated);
    this->misskeyAuthWindow->setWindowModality(Qt::WindowModality::WindowModal);
    this->misskeyAuthWindow->show();
}

// Sends the user through the TootRain server's Slack log-in. `teamId` is the
// workspace to authorise again, when the server has let one go.
void SettingWindow::loginToSlack(const QString &teamId) {
    if (slackAuthWindow) return;
    slackAuthWindow = new TootRainEnterpriseAuthWindow(teamId, this);
    connect(slackAuthWindow, &TootRainEnterpriseAuthWindow::authenticated, this, [=](TootRainSlackAccount *account) {
        slackAccountAuthenticated(account, teamId.isEmpty());
    });
    connect(slackAuthWindow, &TootRainEnterpriseAuthWindow::failed, this, [this](QString error, QUrl helpUrl) {
        if (!error.isEmpty()) TootRainEnterpriseAuthWindow::presentLogInError(this, error, helpUrl);
    });
    connect(slackAuthWindow, &QDialog::finished, this, [this]() {
        slackAuthWindow->deleteLater();
        slackAuthWindow = nullptr;
    });
    slackAuthWindow->setWindowModality(Qt::WindowModality::WindowModal);
    slackAuthWindow->show();
}

void SettingWindow::slackAccountAuthenticated(TootRainSlackAccount *account, bool isNew) {
    if (isNew) {
        SettingManager::shared().startStreaming(account);
    }
    // A workspace that was already switched on has a new session to say its
    // channels on, and a connection to open for it.
    TootRainEnterpriseClient::shared().startStreaming(account);
    loadAccounts();
    reloadAccountButtons();
    if (!isNew) return;

    // A workspace with no channels picked shows nothing at all, and picking
    // them is what the user came to do, so the picker opens itself on a
    // workspace that has just been linked, with its row selected.
    auto accounts = SettingManager::shared().getAccounts();
    for (qsizetype i = 0; i < accounts.size(); i++) {
        if (accounts[i]->uuid == account->uuid) ui->accountTable->selectRow(i);
    }
    qDeleteAll(accounts);
    openSlackChannelSelection(TootRainSlackAccount::accountWithTeamId(account->teamId, this));
}

void SettingWindow::mastodonAccountFinished() {
    delete mastodonOAuthWindow;
    mastodonOAuthWindow = nullptr;
}

void SettingWindow::mastodonAccountAuthenticated(MastodonAccount *newAccount) {
    qDebug() << newAccount->username;
    QList<Account*> list = SettingManager::shared().getAccounts();
    bool isAccountNew = true;
    QList<Account*> newAccounts = QList<Account*>();
    for (auto oldAccount : list) {
        if (oldAccount->fullUsername() == newAccount->fullUsername()) {
            newAccounts.append(newAccount);
            isAccountNew = false;
        } else {
            newAccounts.append(oldAccount);
        }
    }
    if (isAccountNew) {
        newAccounts.append(newAccount);
    }
    SettingManager::shared().saveAccounts(newAccounts);
    qDeleteAll(list);
    list.clear();
    SettingManager::shared().startStreaming(newAccount);
    loadAccounts();
}

void SettingWindow::configureButtonClicked() {
    auto selectedRows = ui->accountTable->selectedItems();
    if (selectedRows.empty()) return;
    int row = selectedRows[0]->row();
    auto accounts = SettingManager::shared().getAccounts();
    if (row >= accounts.count()) return;
    auto selectedAccount = accounts[row];
    if (dynamic_cast<MastodonAccount*>(selectedAccount) != nullptr) {
        openMastodonSettings((MastodonAccount*)selectedAccount);
    } else if (dynamic_cast<MisskeyAccount*>(selectedAccount) != nullptr) {
        openMisskeySettings((MisskeyAccount*)selectedAccount);
    } else if (auto slackAccount = qobject_cast<TootRainSlackAccount *>(selectedAccount)) {
        openSlackChannelSelection(slackAccount);
    }
    for (qsizetype i = 0; i < accounts.size(); i++) {
        if (i != row) {
            delete accounts[i];
        }
    }
    accounts.clear();
}

void SettingWindow::connectButtonClicked() {
    auto selectedRows = ui->accountTable->selectedItems();
    if (selectedRows.empty()) return;
    int row = selectedRows[0]->row();
    auto accounts = SettingManager::shared().getAccounts();
    auto selectedAccount = accounts[row];
    bool isStreaming = StreamManager::shared().isAccountStreaming(selectedAccount);

    if (isStreaming) {
        SettingManager::shared().stopStreaming(selectedAccount);
    } else {
        SettingManager::shared().startStreaming(selectedAccount);
    }
    qDeleteAll(accounts);
    reloadUIFromSettings();
    reloadAccountButtons();
}

void SettingWindow::openMastodonSettings(MastodonAccount *account) {
    if (this->mastodonSettingWindow != nullptr) {
        this->mastodonSettingWindow->show();
    } else {
        MastodonSettingWindow *settingWindow = new MastodonSettingWindow(account, this);
        this->mastodonSettingWindow = settingWindow;
        connect(this->mastodonSettingWindow, &QDialog::finished, this, &SettingWindow::mastodonSettingFinished);
        connect(this->mastodonSettingWindow, &MastodonSettingWindow::accountUpdated, this, &SettingWindow::mastodonSettingUpdated);
        this->mastodonSettingWindow->setWindowModality(Qt::WindowModality::WindowModal);
        this->mastodonSettingWindow->show();
    }
}
void SettingWindow::openMisskeySettings(MisskeyAccount *account) {
    if (this->misskeySettingWindow != nullptr) {
        this->misskeySettingWindow->show();
    } else {
        MisskeySettingWindow *settingWindow = new MisskeySettingWindow(account, this);
        this->misskeySettingWindow = settingWindow;
        connect(this->misskeySettingWindow, &QDialog::finished, this, &SettingWindow::misskeySettingFinished);
        connect(this->misskeySettingWindow, &MisskeySettingWindow::accountUpdated, this, &SettingWindow::misskeySettingUpdated);
        this->misskeySettingWindow->setWindowModality(Qt::WindowModality::WindowModal);
        this->misskeySettingWindow->show();
    }
}

// Takes the account with it. A workspace the server has let go can only be
// authorised again: there is no session to ask about its channels with.
void SettingWindow::openSlackChannelSelection(TootRainSlackAccount *account) {
    if (!account) return;
    if (account->needsAuthentication) {
        loginToSlack(account->teamId);
        delete account;
        return;
    }
    auto picker = new SlackChannelSelectionWindow(account, this);
    connect(picker, &QDialog::finished, picker, &QObject::deleteLater);
    picker->setWindowModality(Qt::WindowModality::WindowModal);
    picker->show();
}

void SettingWindow::mastodonSettingFinished() {
    delete mastodonSettingWindow;
    mastodonSettingWindow = nullptr;
}

void SettingWindow::misskeySettingFinished() {
    delete misskeySettingWindow;
    misskeySettingWindow = nullptr;
}

void SettingWindow::mastodonSettingUpdated(MastodonAccount *newAccount) {
    QList<Account*> list = SettingManager::shared().getAccounts();
    QList<Account*> newAccounts = QList<Account*>();
    for (auto oldAccount : list) {
        if (oldAccount->uuid == newAccount->uuid) {
            newAccounts.append(newAccount);
        } else {
            newAccounts.append(oldAccount);
        }
    }
    SettingManager::shared().saveAccounts(newAccounts);
    qDeleteAll(list);
    list.clear();
    loadAccounts();
    if (StreamManager::shared().isAccountStreaming(newAccount)) {
        StreamManager::shared().reconnect(newAccount, false);
    }
}

void SettingWindow::misskeySettingUpdated(MisskeyAccount *newAccount) {
    QList<Account*> list = SettingManager::shared().getAccounts();
    QList<Account*> newAccounts = QList<Account*>();
    for (auto oldAccount : list) {
        if (oldAccount->uuid == newAccount->uuid) {
            newAccounts.append(newAccount);
        } else {
            newAccounts.append(oldAccount);
        }
    }
    SettingManager::shared().saveAccounts(newAccounts);
    qDeleteAll(list);
    list.clear();
    loadAccounts();
    if (StreamManager::shared().isAccountStreaming(newAccount)) {
        StreamManager::shared().reconnect(newAccount, false);
    }
}

void SettingWindow::misskeyAccountFinished() {
    delete misskeyAuthWindow;
    misskeyAuthWindow = nullptr;
}

void SettingWindow::misskeyAccountAuthenticated(MisskeyAccount *newAccount) {
    qDebug() << newAccount->username;
    QList<Account*> list = SettingManager::shared().getAccounts();
    bool isAccountNew = true;
    QList<Account*> newAccounts = QList<Account*>();
    for (auto oldAccount : list) {
        if (oldAccount->fullUsername() == newAccount->fullUsername()) {
            newAccounts.append(newAccount);
            isAccountNew = false;
        } else {
            newAccounts.append(oldAccount);
        }
    }
    if (isAccountNew) {
        newAccounts.append(newAccount);
    }
    SettingManager::shared().saveAccounts(newAccounts);
    qDeleteAll(list);
    list.clear();
    SettingManager::shared().startStreaming(newAccount);
    loadAccounts();
}

void SettingWindow::screenIndexChanged(int index) {
    bool getIndexOk = false;
    int screenNumber = ui->screenComboBox->itemData(index).toInt(&getIndexOk);
    if (getIndexOk) {
        auto screens = QGuiApplication::screens();
        SettingManager::shared().setScreen(screens[screenNumber]);
    }
}

void SettingWindow::showAvatarCheckBoxChanged(Qt::CheckState checkState) {
    SettingManager::shared().setShowUserAvatar(checkState == Qt::CheckState::Checked);
}

void SettingWindow::textColorButtonClicked() {
    QColor currentColor = SettingManager::shared().textColor();
    QColor color = QColorDialog::getColor(currentColor, this);
    if (!color.isValid()) return;
    SettingManager::shared().setTextColor(color);
    reloadUIFromSettings();
}

void SettingWindow::shadowColorButtonClicked() {
    QColor currentColor = SettingManager::shared().shadowColor();
    QColor color = QColorDialog::getColor(currentColor, this);
    if (!color.isValid()) return;
    SettingManager::shared().setShadowColor(color);
    reloadUIFromSettings();
}

void SettingWindow::fontButtonClicked() {
    bool ok;
    QFont currentFont = SettingManager::shared().font();
    QFont newFont = QFontDialog::getFont(&ok, currentFont, this);
    if (ok) {
        SettingManager::shared().setFont(newFont);
    }
    reloadUIFromSettings();
}

void SettingWindow::textLengthLimitSpinnerChanged(int value) {
    SettingManager::shared().setTextLengthLimit(value);
    reloadUIFromSettings();
}

void SettingWindow::textLengthLimitCheckBoxChanged(Qt::CheckState checked) {
    if (checked == Qt::CheckState::Unchecked) {
        SettingManager::shared().setTextLengthLimit(-1);
    } else {
        SettingManager::shared().setTextLengthLimit(50);
    }
    reloadUIFromSettings();
}

void SettingWindow::speedSliderChanged(int value) {
    SettingManager::shared().setDuration(20 - value);
}

void SettingWindow::opacitySliderChanged(int value) {
    SettingManager::shared().setOpacity(value / 100.0f);
}

void SettingWindow::hideUrlCheckboxChanged(Qt::CheckState checkState) {
    SettingManager::shared().setHideUrl(checkState == Qt::CheckState::Checked);
}

void SettingWindow::ignoreContentWarningCheckboxChanged(Qt::CheckState checkState) {
    SettingManager::shared().setIgnoreContentWarning(checkState == Qt::CheckState::Checked);
}

void SettingWindow::checkOrUpdateClicked() {
    if (hasNewVersion) {
        runUpdate();
    } else {
        checkForUpdate();
    }
}

void SettingWindow::checkForUpdate() {
    if (hasNewVersion) return;

    ui->updateStatusLabel->setText(tr("Checking for update..."));
    ui->checkOrUpdateButton->setEnabled(false);

    SettingManager::shared().checkForUpdate([=](bool hasUpdate) {
        hasNewVersion = hasUpdate;
        ui->checkOrUpdateButton->setEnabled(true);

        if (hasNewVersion) {
            ui->updateStatusLabel->setText(tr("New version available"));
            ui->checkOrUpdateButton->setText(tr("Click here to update"));
        } else {
            ui->updateStatusLabel->setText(tr("No update available"));
        }
    });
}

void SettingWindow::updateErrored(QProcess::ProcessError error) {
    QMessageBox msgBox;

    switch (error) {
    case QProcess::ProcessError::ReadError:
        msgBox.setText("ReadError");
        break;
    case QProcess::ProcessError::UnknownError:
        msgBox.setText("UnknownError");
        break;
    case QProcess::ProcessError::WriteError:
        msgBox.setText("WriteError");
        break;
    case QProcess::ProcessError::Crashed:
        msgBox.setText("Crashed");
        break;
    case QProcess::ProcessError::FailedToStart:
        msgBox.setText("FailedToStart");
        break;
    case QProcess::ProcessError::Timedout:
        msgBox.setText("Timedout");
        break;
    }
    msgBox.exec();
    ui->checkOrUpdateButton->setEnabled(true);
}

void SettingWindow::runUpdate() {
    if (!hasNewVersion) return;
    ui->updateStatusLabel->setText(tr("Updating..."));
    ui->checkOrUpdateButton->setEnabled(false);
    QString maintenanceToolPath = SettingManager::shared().maintenanceToolPath();
    QString myPath = QCoreApplication::applicationDirPath();
    QDir myDir = QDir(myPath);
    QString absPath = QDir::cleanPath(myDir.absoluteFilePath(maintenanceToolPath));
    qDebug() << "Update binary path: " << absPath;
    updateProcess.start(absPath, {"update", "-c"});
}

void SettingWindow::updateFinished(int exitCode, QProcess::ExitStatus exitStatus) {
    ui->updateStatusLabel->setText(tr("Restarting..."));
    qint64 pid;
    auto started = QProcess::startDetached(QCoreApplication::applicationFilePath(), {}, "", &pid);
    qDebug() << "started:" << started << " pid:" << pid;
    QCoreApplication::exit(0);
}

void SettingWindow::imageFinishedDownloading(QUrl url) {
    if (loadingAccountAvatarUrls.contains(url)) {
        loadAccounts();
    }
}
