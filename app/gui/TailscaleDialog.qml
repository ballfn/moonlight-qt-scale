import QtQuick 2.9
import QtQuick.Controls 2.2
import QtQuick.Layouts 1.3

import TailscaleManager 1.0
import ComputerManager 1.0

Dialog {
    id: tailscaleDialog
    title: qsTr("Tailscale Plugin (Userspace)")
    modal: true
    anchors.centerIn: parent
    width: Math.min(parent ? parent.width - 40 : 620, 620)
    height: Math.min(parent ? parent.height - 40 : 540, 540)
    standardButtons: Dialog.Close

    ColumnLayout {
        anchors.fill: parent
        spacing: 12

        // Status banner
        Rectangle {
            Layout.fillWidth: true
            height: 54
            radius: 6
            color: TailscaleManager.running ? "#1b3a2b" : (TailscaleManager.state === "NeedsLogin" ? "#3b2f13" : "#262a33")
            border.color: TailscaleManager.running ? "#2ecc71" : (TailscaleManager.state === "NeedsLogin" ? "#f1c40f" : "#444c5c")
            border.width: 1

            RowLayout {
                anchors.fill: parent
                anchors.margins: 10
                spacing: 10

                Rectangle {
                    width: 12
                    height: 12
                    radius: 6
                    color: TailscaleManager.running ? "#2ecc71" : (TailscaleManager.state === "NeedsLogin" ? "#f1c40f" : "#95a5a6")
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2

                    Label {
                        text: {
                            if (!TailscaleManager.pluginAvailable)
                                return qsTr("Plugin not loaded")
                            if (TailscaleManager.running)
                                return qsTr("Connected: %1 (%2)").arg(TailscaleManager.selfName).arg(TailscaleManager.selfIp)
                            if (TailscaleManager.state === "NeedsLogin")
                                return qsTr("Authentication required")
                            return qsTr("Status: %1").arg(TailscaleManager.state)
                        }
                        font.bold: true
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }

                    Label {
                        visible: TailscaleManager.errorString.length > 0
                        text: TailscaleManager.errorString
                        color: "#ff7675"
                        font.pointSize: 9
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                }

                Button {
                    text: TailscaleManager.state === "Stopped" ? qsTr("Connect") : qsTr("Disconnect")
                    enabled: TailscaleManager.pluginAvailable
                    onClicked: {
                        if (TailscaleManager.state === "Stopped") {
                            TailscaleManager.start(authKeyField.text)
                        } else {
                            TailscaleManager.stop()
                        }
                    }
                }

                Button {
                    text: qsTr("Logout")
                    visible: TailscaleManager.running || TailscaleManager.state === "NeedsLogin"
                    onClicked: TailscaleManager.logout()
                }
            }
        }

        // Hostname & AuthKey row (shown when stopped or needs login)
        GridLayout {
            Layout.fillWidth: true
            columns: 2
            columnSpacing: 10
            rowSpacing: 8
            visible: !TailscaleManager.running

            Label {
                text: qsTr("Device Name:")
            }

            TextField {
                id: hostnameField
                Layout.fillWidth: true
                text: TailscaleManager.hostname
                placeholderText: "moonlight-portable"
                onEditingFinished: TailscaleManager.hostname = text
            }

            Label {
                text: qsTr("Auth Key (optional):")
            }

            TextField {
                id: authKeyField
                Layout.fillWidth: true
                echoMode: TextInput.Password
                placeholderText: "tskey-auth-... (leave empty for browser login)"
            }
        }

        // Browser login URL box
        Rectangle {
            Layout.fillWidth: true
            height: 68
            radius: 6
            color: "#1e222a"
            border.color: "#f1c40f"
            border.width: 1
            visible: TailscaleManager.authUrl.length > 0 && !TailscaleManager.running

            RowLayout {
                anchors.fill: parent
                anchors.margins: 10
                spacing: 10

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2

                    Label {
                        text: qsTr("Sign in to Tailscale in your browser:")
                        font.bold: true
                    }

                    TextField {
                        Layout.fillWidth: true
                        readOnly: true
                        selectByMouse: true
                        text: TailscaleManager.authUrl
                        font.pointSize: 9
                    }
                }

                Button {
                    text: qsTr("Open Browser")
                    highlighted: true
                    onClicked: Qt.openUrlExternally(TailscaleManager.authUrl)
                }
            }
        }

        // Peers header
        RowLayout {
            Layout.fillWidth: true
            Label {
                text: qsTr("Tailnet Peers (%1)").arg(TailscaleManager.peers.length)
                font.bold: true
                Layout.fillWidth: true
            }
            Button {
                text: qsTr("Refresh")
                enabled: TailscaleManager.running
                onClicked: TailscaleManager.refreshStatus()
            }
        }

        // Peers list
        ListView {
            id: peersList
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: TailscaleManager.peers
            spacing: 6

            Label {
                anchors.centerIn: parent
                visible: peersList.count === 0
                opacity: 0.65
                text: TailscaleManager.running
                      ? qsTr("No peers found in your tailnet.")
                      : qsTr("Connect to Tailscale to see your tailnet PCs.")
            }

            delegate: Rectangle {
                width: peersList.width
                height: 52
                radius: 6
                color: "#232730"
                border.color: modelData.online ? "#2e4d3d" : "#343a46"

                RowLayout {
                    anchors.fill: parent
                    anchors.margins: 10
                    spacing: 10

                    Rectangle {
                        width: 10
                        height: 10
                        radius: 5
                        color: modelData.online ? "#2ecc71" : "#7f8c8d"
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 1

                        Label {
                            text: modelData.name + (modelData.os ? (" (" + modelData.os + ")") : "")
                            font.bold: true
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }

                        Label {
                            text: modelData.ip + (modelData.dnsName ? ("  •  " + modelData.dnsName) : "")
                            opacity: 0.75
                            font.pointSize: 9
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }
                    }

                    Button {
                        text: qsTr("Add PC")
                        enabled: TailscaleManager.running
                        onClicked: {
                            ComputerManager.addNewHostManually(modelData.ip)
                            tailscaleDialog.close()
                        }
                    }
                }
            }
        }
    }
}
