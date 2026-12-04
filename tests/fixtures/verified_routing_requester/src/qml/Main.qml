import QtQuick

// The button asks for evm.verified_routing.operate on its click.
// tests/intents.mjs reads requester.status.
Rectangle {
    id: root
    objectName: "requester.root"
    color: "white"

    readonly property var backend: logos.module("verified_routing_requester")
    property bool ready: false

    Connections {
        target: logos
        function onViewModuleReadyChanged(moduleName, isReady) {
            if (moduleName === "verified_routing_requester") root.ready = isReady && root.backend !== null
        }
    }
    Component.onCompleted: root.ready = root.backend !== null && logos.isViewModuleReady("verified_routing_requester")

    Column {
        anchors.centerIn: parent
        spacing: 8
        Text { objectName: "requester.status"; text: "Status: " + (root.ready ? root.backend.status : "connecting") }
        Rectangle {
            objectName: "requester.ask"
            width: 200; height: 36
            color: "#ddd"
            Text { anchors.centerIn: parent; text: "Operate verified routing" }
            MouseArea { anchors.fill: parent; onClicked: root.backend.ask() }
        }
    }
}
