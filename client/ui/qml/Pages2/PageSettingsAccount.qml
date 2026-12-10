import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import PageEnum 1.0
import Style 1.0

import "./"
import "../Controls2"
import "../Controls2/TextTypes"
import "../Config"

PageType {
    id: root

    property int syncMode: 0
    property int gdriveAuthMode: 0
    property bool showAddVdsForm: false
    property string pendingVpnServerId: ""

    function activateVpnForServer(targetServerId) {
        if (ConnectionController.isConnected || ConnectionController.isConnectionInProgress) {
            root.pendingVpnServerId = targetServerId
            ConnectionController.closeConnection()
            return
        }
        ServersUiController.setDefaultServer(targetServerId)
        if (ServersUiController.serverHasInstalledContainers(targetServerId)) {
            ConnectionController.openConnection()
        } else if (ServersUiController.isServerHasWriteAccess(targetServerId)) {
            PageController.showBusyIndicator(true)
            Qt.callLater(function() {
                InstallController.scanServerForInstalledContainers(targetServerId)
                PageController.showBusyIndicator(false)
                if (ServersUiController.serverHasInstalledContainers(targetServerId)) {
                    ConnectionController.openConnection()
                } else {
                    ServersUiController.setProcessedServerId(targetServerId)
                    PageController.goToPage(PageEnum.PageSetupWizardEasy)
                }
            })
        } else {
            ServersUiController.setProcessedServerId(targetServerId)
            ConnectionController.openConnection()
        }
    }

    Connections {
        target: ConnectionController

        function onConnectionStateChanged() {
            if (!ConnectionController.isConnected && !ConnectionController.isConnectionInProgress && root.pendingVpnServerId !== "") {
                var targetId = root.pendingVpnServerId
                root.pendingVpnServerId = ""
                root.activateVpnForServer(targetId)
            }
        }
    }

    Connections {
        target: AccountController

        function onLoginSucceeded() {
            root.showAddVdsForm = false
            vdsNameField.textField.clear()
            vdsHostField.textField.clear()
            vdsSecretField.textField.clear()
            PageController.showNotificationMessage(qsTr("Server synced and ready for VPN"))
        }

        function onLoginFailed(error) {
            PageController.showErrorMessage(error)
        }

        function onSyncFinished(success, message) {
            if (success) {
                PageController.showNotificationMessage(message)
            } else {
                PageController.showErrorMessage(message)
            }
        }
    }

    FlickableType {
        id: flickable

        anchors.top: parent.top
        anchors.bottom: bottomContainer.top
        anchors.left: parent.left
        anchors.right: parent.right

        contentHeight: content.implicitHeight + 24

        ColumnLayout {
            id: content

            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right

            spacing: 0

            NavigationBarType {
                Layout.fillWidth: true

                title: qsTr("Account & Sync")
                description: AccountController.isLoggedIn ?
                    qsTr("Your account is connected. Custom servers and protocols are kept in sync.") :
                    qsTr("Sign in to synchronize your self-hosted servers, credentials and settings across devices.")
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 16
                Layout.rightMargin: 16
                Layout.topMargin: 8

                spacing: 16

                SegmentedControlType {
                    Layout.fillWidth: true
                    visible: !AccountController.isLoggedIn

                    model: [qsTr("My VDS"), qsTr("Sync Server"), qsTr("Google Drive")]
                    currentIndex: root.syncMode

                    onActivated: function(index) {
                        root.syncMode = index
                    }
                }

                NotificationType {
                    Layout.fillWidth: true
                    visible: !AccountController.isLoggedIn && root.syncMode === 0

                    text: qsTr("Synchronize servers and settings directly over SSH using your own VDS ($HOME/.amnezia/sync.json). No external accounts, API tokens or consoles required.")
                }

                BasicCardType {
                    Layout.fillWidth: true
                    visible: !AccountController.isLoggedIn && root.syncMode === 0 && AccountController.hasConfiguredVds

                    text: qsTr("Use configured VDS")
                    subtitle: AccountController.configuredVdsLabel
                    badgeText: qsTr("1-tap")
                    icon.source: "qrc:/images/controls/server.svg"
                    enabled: !AccountController.isSyncing

                    onClicked: {
                        AccountController.connectConfiguredVds()
                    }
                }

                NotificationType {
                    Layout.fillWidth: true
                    visible: !AccountController.isLoggedIn && root.syncMode === 1

                    text: qsTr("Sign in with your email, password and sync server address (for example http://192.168.1.10:8080 or https://sync.example.com) to upload and restore your custom servers.")
                }

                NotificationType {
                    Layout.fillWidth: true
                    visible: !AccountController.isLoggedIn && root.syncMode === 2

                    text: root.gdriveAuthMode === 0 ?
                        qsTr("Google Drive OAuth2 (PKCE): opens Google Sign-In in your browser, saves a refresh token automatically and keeps Drive sync active without hourly logins.") :
                        qsTr("Manual Token: paste an OAuth2 access token with drive.appdata scope (for example from Google OAuth 2.0 Playground). Manual tokens expire after ~1 hour.")
                }

                SegmentedControlType {
                    Layout.fillWidth: true
                    visible: !AccountController.isLoggedIn && root.syncMode === 2

                    model: [qsTr("Browser OAuth2"), qsTr("Manual Token")]
                    currentIndex: root.gdriveAuthMode

                    onActivated: function(index) {
                        root.gdriveAuthMode = index
                    }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 16
                    visible: !AccountController.isLoggedIn || root.showAddVdsForm

                    TextFieldType {
                        id: vdsNameField
                        Layout.fillWidth: true
                        visible: root.syncMode === 0 || (AccountController.isLoggedIn && root.showAddVdsForm)
                        headerText: qsTr("Server Name (optional)")
                        placeholderText: qsTr("My VDS (Frankfurt)")
                    }

                    TextFieldType {
                        id: vdsHostField
                        Layout.fillWidth: true
                        visible: root.syncMode === 0 || (AccountController.isLoggedIn && root.showAddVdsForm)
                        headerText: qsTr("VDS IP address [:port]")
                        placeholderText: "185.10.20.30:22"
                    }

                    TextFieldType {
                        id: vdsUserField
                        Layout.fillWidth: true
                        visible: root.syncMode === 0 || (AccountController.isLoggedIn && root.showAddVdsForm)
                        headerText: qsTr("SSH Username")
                        placeholderText: "root"
                        textField.text: "root"
                    }

                    TextFieldType {
                        id: vdsSecretField
                        Layout.fillWidth: true
                        visible: root.syncMode === 0 || (AccountController.isLoggedIn && root.showAddVdsForm)
                        headerText: qsTr("Password or SSH private key")
                        placeholderText: qsTr("Enter SSH password or private key")
                        passwordToggle: true
                        textField.echoMode: TextInput.Password
                    }

                    TextFieldType {
                        id: emailField
                        Layout.fillWidth: true
                        visible: !AccountController.isLoggedIn && (root.syncMode === 1 || (root.syncMode === 2 && root.gdriveAuthMode === 1))
                        headerText: root.syncMode === 2 ? qsTr("Google Account Email (optional)") : qsTr("Account Email")
                        placeholderText: "user@example.com"
                        textField.inputMethodHints: Qt.ImhEmailCharactersOnly
                    }

                    TextFieldType {
                        id: passwordField
                        Layout.fillWidth: true
                        visible: !AccountController.isLoggedIn && root.syncMode === 1
                        headerText: qsTr("Password")
                        placeholderText: qsTr("Enter password")
                        passwordToggle: true
                        textField.echoMode: TextInput.Password
                    }

                    TextFieldType {
                        id: serverUrlField
                        Layout.fillWidth: true
                        visible: !AccountController.isLoggedIn && root.syncMode === 1
                        headerText: qsTr("Sync Server URL")
                        placeholderText: "http://192.168.1.10:8080"
                        textField.text: (AccountController.isGoogleDrive || AccountController.isVdsSync) ? "" : AccountController.serverUrl
                    }

                    TextFieldType {
                        id: oauthClientIdField
                        Layout.fillWidth: true
                        visible: !AccountController.isLoggedIn && root.syncMode === 2 && root.gdriveAuthMode === 0
                        headerText: qsTr("Google OAuth Client ID")
                        placeholderText: "xxxx.apps.googleusercontent.com"
                        textField.text: AccountController.oauthClientId
                    }

                    TextFieldType {
                        id: oauthClientSecretField
                        Layout.fillWidth: true
                        visible: !AccountController.isLoggedIn && root.syncMode === 2 && root.gdriveAuthMode === 0
                        headerText: qsTr("Client Secret (if Desktop/Web client)")
                        placeholderText: qsTr("GOCSPX-... (optional for public clients)")
                        passwordToggle: true
                        textField.echoMode: TextInput.Password
                        textField.text: AccountController.oauthClientSecret
                    }

                    TextFieldType {
                        id: gdriveTokenField
                        Layout.fillWidth: true
                        visible: !AccountController.isLoggedIn && root.syncMode === 2 && root.gdriveAuthMode === 1
                        headerText: qsTr("Google OAuth2 Access Token")
                        placeholderText: "ya29...."
                        passwordToggle: true
                        textField.echoMode: TextInput.Password
                    }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 12
                    visible: AccountController.isLoggedIn

                    BasicCardType {
                        Layout.fillWidth: true
                        text: AccountController.email
                        subtitle: AccountController.isVdsSync ?
                            qsTr("VDS SSH (%1)").arg(AccountController.serverUrl) :
                            (AccountController.isGoogleDrive ?
                                (AccountController.hasRefreshToken ? qsTr("Google Drive (Auto-refresh OAuth2)") : qsTr("Google Drive (appDataFolder)")) :
                                AccountController.serverUrl)
                        badgeText: qsTr("Active")
                        icon.source: "qrc:/images/controls/refresh-cw.svg"
                    }

                    SmallTextType {
                        Layout.fillWidth: true
                        Layout.topMargin: 8
                        visible: ServersUiController.getServersCount() > 0
                        text: qsTr("My VDS & VPN Servers (toggle to enable VPN)")
                    }

                    Repeater {
                        model: ServersModel

                        delegate: ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 4

                            ListItemType {
                                Layout.fillWidth: true
                                text: name
                                subtitle: (isDefault && ConnectionController.isConnected) ?
                                    (hostName + " · " + qsTr("VPN Connected")) :
                                    (hasInstalledContainers ?
                                        (hostName + " · " + qsTr("VPN Ready")) :
                                        (hostName + " · " + qsTr("Toggle VPN to install")))
                                icon.source: "qrc:/images/controls/server.svg"

                                onClicked: {
                                    vpnServerSwitch.toggle()
                                    vpnServerSwitch.toggled()
                                }

                                SwitchType {
                                    id: vpnServerSwitch

                                    focusPolicy: Qt.NoFocus
                                    checked: isDefault && (ConnectionController.isConnected || ConnectionController.isConnectionInProgress)

                                    onToggled: {
                                        if (isDefault && (ConnectionController.isConnected || ConnectionController.isConnectionInProgress)) {
                                            root.pendingVpnServerId = ""
                                            ConnectionController.closeConnection()
                                        } else {
                                            root.activateVpnForServer(serverId)
                                        }
                                    }
                                }
                            }

                            LinkButtonType {
                                Layout.leftMargin: 16
                                visible: hasWriteAccess && !AccountController.isVdsHostActive(hostName)
                                text: qsTr("Set as primary sync server")
                                onClicked: AccountController.connectVdsById(serverId)
                            }

                            LinkButtonType {
                                Layout.leftMargin: 16
                                visible: !hasWriteAccess && !isServerFromGatewayApi && hostName !== ""
                                text: qsTr("Enable SSH sync on this server")
                                onClicked: {
                                    vdsNameField.textField.text = name
                                    vdsHostField.textField.text = hostName
                                    root.showAddVdsForm = true
                                }
                            }
                        }
                    }

                    ButtonType {
                        Layout.fillWidth: true
                        variant: ButtonType.Secondary
                        text: root.showAddVdsForm ? qsTr("Hide Add VDS Form") : qsTr("+ Add VDS server (Sync & VPN)")

                        onClicked: {
                            root.showAddVdsForm = !root.showAddVdsForm
                        }
                    }

                    ListItemType {
                        Layout.fillWidth: true
                        text: qsTr("Last synchronized")
                        subtitle: AccountController.lastSyncTime !== "" ? AccountController.lastSyncTime : qsTr("Never")
                        icon.source: "qrc:/images/controls/history.svg"
                    }

                    NotificationType {
                        Layout.fillWidth: true
                        text: qsTr("All added VDS servers keep your configs mirrored and can be switched on for VPN at any time.")
                    }
                }
            }
        }
    }

    Item {
        id: bottomContainer

        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: bottomButtons.implicitHeight + 16 + PageController.safeAreaBottomMargin

        ColumnLayout {
            id: bottomButtons

            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.leftMargin: 16
            anchors.rightMargin: 16
            anchors.bottomMargin: 8 + PageController.safeAreaBottomMargin

            spacing: 8

            ButtonType {
                Layout.fillWidth: true
                visible: !AccountController.isLoggedIn || root.showAddVdsForm
                text: (AccountController.isLoggedIn || root.syncMode === 0) ? qsTr("Connect VDS & Add Server") :
                    (root.syncMode === 2 ?
                        (root.gdriveAuthMode === 0 ? qsTr("Sign in with Google (Browser)") : qsTr("Connect Google Drive & Sync")) :
                        qsTr("Sign In & Synchronize"))
                loading: AccountController.isSyncing
                enabled: (AccountController.isLoggedIn || root.syncMode === 0) ?
                    (vdsHostField.textField.text.length > 0 && vdsUserField.textField.text.length > 0 && vdsSecretField.textField.text.length > 0) :
                    (root.syncMode === 2 ?
                        (root.gdriveAuthMode === 0 ? oauthClientIdField.textField.text.length > 0 : gdriveTokenField.textField.text.length > 0) :
                        (emailField.textField.text.length > 0 && passwordField.textField.text.length > 0 && serverUrlField.textField.text.length > 0))

                onClicked: {
                    if (AccountController.isLoggedIn || root.syncMode === 0) {
                        AccountController.loginVds(vdsHostField.textField.text, vdsUserField.textField.text, vdsSecretField.textField.text, vdsNameField.textField.text)
                    } else if (root.syncMode === 2) {
                        if (root.gdriveAuthMode === 0) {
                            AccountController.startGoogleOAuth(oauthClientIdField.textField.text, oauthClientSecretField.textField.text)
                        } else {
                            AccountController.loginGoogleDrive(emailField.textField.text, gdriveTokenField.textField.text)
                        }
                    } else {
                        AccountController.login(emailField.textField.text, passwordField.textField.text, serverUrlField.textField.text)
                    }
                }
            }

            ButtonType {
                Layout.fillWidth: true
                visible: !AccountController.isLoggedIn && AccountController.isWaitingBrowserAuth
                variant: ButtonType.Secondary
                text: qsTr("Cancel Google Sign-In")

                onClicked: {
                    AccountController.cancelGoogleOAuth()
                }
            }

            ButtonType {
                Layout.fillWidth: true
                visible: AccountController.isLoggedIn
                text: qsTr("Synchronize Now")
                loading: AccountController.isSyncing
                leftImageSource: "qrc:/images/controls/refresh-cw.svg"

                onClicked: {
                    AccountController.syncSettings()
                }
            }

            ButtonType {
                Layout.fillWidth: true
                visible: AccountController.isLoggedIn
                variant: ButtonType.Destructive
                text: qsTr("Disconnect Account")

                onClicked: {
                    AccountController.logout()
                }
            }
        }
    }
}
