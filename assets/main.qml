import bb.cascades 1.4
import bb.system 1.2
import QtQuick 1.0

Page {
    id: mainPage
    property int flashingIndex: -1
    property int focusedProfileIndex: -1
    property int selectedProfileIndex: -1
    property int editingProfileIndex: -1
    property int deleteProfileIndex: -1
    property int profileMenuProfileIndex: -1
    property int profileMenuFocusIndex: -1
    property int profileGridColumns: 3
    property int profileMenuWidth: 448
    property int profileMenuActionCount: 2
    property int profileMenuItemHeight: 88
    property int profileMenuSlideDuration: 190
    property int profileMenuScrimFadeDuration: 140
    property int touchSelectOnlyIndex: -1
    property bool syncingGridSelection: false
    property bool profileMenuOpen: false
    property bool rdpViewVisible: false
    property real rdpFrameWidth: 1
    property real rdpFrameHeight: 1
    property bool pinchScrollActive: false
    property real pinchScrollLastX: 0
    property real pinchScrollLastY: 0
    property int pinchScrollLogCounter: 0
    property bool pinchScrollIgnoreFirstUpdate: false
    property string sessionNotice: ""

    titleBar: TitleBar {
        title: ""
        visibility: ChromeVisibility.Hidden
    }

    actionBarVisibility: mainPage.rdpViewVisible ?
                         ChromeVisibility.Hidden : ChromeVisibility.Visible
    actionBarAutoHideBehavior: ActionBarAutoHideBehavior.Disabled

    actions: [
        ActionItem {
            title: ""
            imageSource: "asset:///icons/ic_add.png"
            enabled: !mainPage.profileMenuOpen
            ActionBar.placement: ActionBarPlacement.Signature

            onTriggered: {
                mainPage.openAddSheet()
            }
        },
        ActionItem {
            title: "Menu"
            imageSource: "asset:///icons/ic_menu.png"
            enabled: !mainPage.profileMenuOpen
            ActionBar.placement: ActionBarPlacement.OnBar

            onTriggered: {
                mainPage.openProfileMenu()
            }
        }
    ]

    Container {
        objectName: "rootContainer"
        horizontalAlignment: HorizontalAlignment.Fill
        verticalAlignment: VerticalAlignment.Fill
        background: Color.create("#0b0f14")
        layout: DockLayout {
        }

        ListView {
            id: pcGrid
            objectName: "pcGrid"
            property variant pageRoot: mainPage
            visible: !mainPage.rdpViewVisible
            enabled: !mainPage.profileMenuOpen
            horizontalAlignment: HorizontalAlignment.Fill
            verticalAlignment: VerticalAlignment.Fill
            focusPolicy: mainPage.profileMenuOpen ? FocusPolicy.None : FocusPolicy.KeyAndTouch
            leftPadding: 6
            rightPadding: 6
            topPadding: 64
            bottomPadding: 18

            layout: GridListLayout {
                columnCount: mainPage.profileGridColumns
                cellAspectRatio: 1.0
            }

            dataModel: ArrayDataModel {
                id: pcModel
            }

            function itemType(data, indexPath) {
                return ""
            }

            listItemComponents: [
                ListItemComponent {
                    type: ""

                    Container {
                        id: cardRoot
                        property bool cascadesActive: ListItem.active
                        property bool cascadesSelected: ListItem.selected
                        property bool cascadesFocused: focused
                        property bool cascadesNavigationHighlighted: navigation.wantsHighlight
                        navigation.focusPolicy: NavigationFocusPolicy.Focusable
                        navigation.defaultHighlightEnabled: false
                        background: ListItemData.flash ? Color.create("#0a84c6") :
                                    (ListItemData.focused ? Color.create("#143845") :
                                                            Color.create("#18242d"))
                        leftPadding: 10
                        rightPadding: 10
                        topPadding: 10
                        bottomPadding: 8

                        contextActions: [
                            ActionSet {
                                title: ListItemData.name
                                subtitle: ListItemData.hostLine

                                ActionItem {
                                    title: "Modify"
                                    imageSource: "asset:///icons/ic_modify.png"

                                    onTriggered: {
                                        var page = cardRoot.ListItem.view.pageRoot
                                        var index = cardRoot.ownIndex()
                                        page.openModifySheetForIndex(index)
                                    }
                                }

                                DeleteActionItem {
                                    title: "Delete"
                                    imageSource: "asset:///icons/ic_delete.png"

                                    onTriggered: {
                                        var page = cardRoot.ListItem.view.pageRoot
                                        var index = cardRoot.ownIndex()
                                        page.confirmDeleteProfileAtIndex(index)
                                    }
                                }
                            }
                        ]

                        contextMenuHandler: ContextMenuHandler {
                            onPopulating: {
                                var page = cardRoot.ListItem.view.pageRoot
                                var index = cardRoot.ownIndex()
                                if (page.isValidProfileIndex(index)) {
                                    page.touchSelectOnlyIndex = -1
                                    page.setFocusedProfileIndex(index)
                                    profileStore.log("profile_context_menu_populating index=" +
                                                     index + " name=\"" +
                                                     pcModel.value(index).name + "\"")
                                } else {
                                    event.abort()
                                }
                            }
                        }

                        function ownIndex() {
                            if (cardRoot.ListItem.indexPath &&
                                    cardRoot.ListItem.indexPath.length > 0) {
                                return Number(cardRoot.ListItem.indexPath[0])
                            }
                            return -1
                        }

                        function syncVisibleFocus(reason) {
                            var page = cardRoot.ListItem.view.pageRoot
                            var index = cardRoot.ownIndex()
                            if (!page.isValidProfileIndex(index) ||
                                    page.rdpViewVisible || page.profileMenuOpen) {
                                return
                            }
                            if (page.focusedProfileIndex === index) {
                                return
                            }

                            page.touchSelectOnlyIndex = -1
                            page.setFocusedProfileIndex(index, false)
                            profileStore.log("profile_card_focus_sync index=" +
                                             index + " reason=" + reason)
                        }

                        onCascadesFocusedChanged: {
                            if (cascadesFocused) {
                                cardRoot.syncVisibleFocus("control")
                            }
                        }

                        onCascadesNavigationHighlightedChanged: {
                            if (cascadesNavigationHighlighted) {
                                cardRoot.syncVisibleFocus("navigation")
                            }
                        }

                        onCascadesActiveChanged: {
                            if (cascadesActive) {
                                cardRoot.syncVisibleFocus("active")
                            }
                        }

                        onCascadesSelectedChanged: {
                            if (cascadesSelected &&
                                    !cardRoot.ListItem.view.pageRoot.syncingGridSelection) {
                                cardRoot.syncVisibleFocus("selected")
                            }
                        }

                        onTouch: {
                            if (event.touchType == TouchType.Down) {
                                var page = cardRoot.ListItem.view.pageRoot
                                var index = cardRoot.ownIndex()
                                if (page.currentGridProfileIndex() !== index) {
                                    page.touchSelectOnlyIndex = index
                                    page.setFocusedProfileIndex(index, false)
                                } else {
                                    page.touchSelectOnlyIndex = -1
                                }
                            }
                        }

                        Label {
                            text: ListItemData.name
                            multiline: false
                            textStyle.fontSize: FontSize.Large
                            textStyle.fontWeight: FontWeight.Bold
                            textStyle.color: Color.White
                        }

                        Label {
                            text: ListItemData.hostLine
                            multiline: false
                            textStyle.fontSize: FontSize.XSmall
                            textStyle.color: (ListItemData.flash || ListItemData.focused) ?
                                             Color.create("#e8f8ff") : Color.create("#b9cad2")
                        }

                        Label {
                            text: ListItemData.userLine
                            multiline: false
                            textStyle.fontSize: FontSize.XSmall
                            textStyle.color: (ListItemData.flash || ListItemData.focused) ?
                                             Color.create("#d0ecf6") : Color.create("#8da2ad")
                        }
                    }
                }
            ]

            onTriggered: {
                var index = Number(indexPath[0])
                if (mainPage.touchSelectOnlyIndex === index) {
                    mainPage.touchSelectOnlyIndex = -1
                    mainPage.setFocusedProfileIndex(index, false)
                    profileStore.log("profile_touch_select_only index=" + index +
                                     " name=\"" + pcModel.value(index).name + "\"")
                    return
                }

                mainPage.touchSelectOnlyIndex = -1
                var item = dataModel.data(indexPath)
                mainPage.setFocusedProfileIndex(index, false)
                mainPage.closeProfileMenu(false)
                mainPage.flashProfile(index)
                profileStore.log("profile_triggered name=\"" + item.name + "\" host=\"" + item.host + "\"")
                mainPage.openRdpProfile(item)
            }

            onSelectionChanged: {
                if (selected && indexPath.length > 0 && !mainPage.syncingGridSelection) {
                    profileStore.log("profile_grid_selection_event index=" +
                                     Number(indexPath[0]) + " source=cascades")
                    mainPage.setFocusedProfileIndex(indexPath[0], false)
                }
            }

            onActivationChanged: {
                if (indexPath.length > 0 && !mainPage.syncingGridSelection) {
                    profileStore.log("profile_grid_activation_event index=" +
                                     Number(indexPath[0]))
                    mainPage.setFocusedProfileIndex(indexPath[0], false)
                }
            }

            onCreationCompleted: {
                mainPage.loadProfiles()
                pcGrid.requestFocus()
            }
        }

        Container {
            id: appHeader
            visible: !mainPage.rdpViewVisible
            enabled: !mainPage.rdpViewVisible
            horizontalAlignment: HorizontalAlignment.Fill
            verticalAlignment: VerticalAlignment.Top
            preferredHeight: 54
            leftPadding: 16
            rightPadding: 16
            background: Color.create("#05070a")
            layout: DockLayout {
            }

            Label {
                text: "BB10RDP"
                horizontalAlignment: HorizontalAlignment.Left
                verticalAlignment: VerticalAlignment.Center
                textStyle.color: Color.White
                textStyle.fontSize: FontSize.Medium
                textStyle.fontWeight: FontWeight.Bold
            }
        }

        Container {
            id: sessionNoticeBanner
            visible: !mainPage.rdpViewVisible && mainPage.sessionNotice.length > 0
            horizontalAlignment: HorizontalAlignment.Fill
            verticalAlignment: VerticalAlignment.Top
            leftMargin: 8
            rightMargin: 8
            topMargin: 62
            leftPadding: 12
            rightPadding: 12
            preferredHeight: 44
            background: Color.create("#17232c")
            layout: DockLayout {
            }

            Label {
                text: mainPage.sessionNotice
                horizontalAlignment: HorizontalAlignment.Center
                verticalAlignment: VerticalAlignment.Center
                multiline: false
                textStyle.color: Color.White
                textStyle.fontSize: FontSize.XSmall
                textStyle.textAlign: TextAlign.Center
            }
        }

        Container {
            id: profileMenuOverlay
            visible: !mainPage.rdpViewVisible && mainPage.profileMenuOpen
            enabled: visible
            horizontalAlignment: HorizontalAlignment.Fill
            verticalAlignment: VerticalAlignment.Fill
            layout: DockLayout {
            }

            onVisibleChanged: {
                if (visible) {
                    mainPage.playProfileMenuOpenAnimation()
                }
            }

            Container {
                id: profileMenuScrim
                horizontalAlignment: HorizontalAlignment.Fill
                verticalAlignment: VerticalAlignment.Fill
                background: Color.Black
                opacity: 0.45

                gestureHandlers: [
                    TapHandler {
                        onTapped: {
                            mainPage.closeProfileMenu()
                        }
                    }
                ]

                animations: [
                    FadeTransition {
                        id: profileMenuScrimFadeIn
                        fromOpacity: 0.0
                        toOpacity: 0.45
                        duration: mainPage.profileMenuScrimFadeDuration
                        easingCurve: StockCurve.Linear
                    }
                ]
            }

            Container {
                id: profileMenuPanel
                horizontalAlignment: HorizontalAlignment.Right
                verticalAlignment: VerticalAlignment.Fill
                preferredWidth: mainPage.profileMenuWidth
                minWidth: mainPage.profileMenuWidth
                maxWidth: mainPage.profileMenuWidth
                topPadding: 0
                background: Color.Black

                animations: [
                    TranslateTransition {
                        id: profileMenuPanelSlideIn
                        fromX: mainPage.profileMenuWidth
                        toX: 0
                        duration: mainPage.profileMenuSlideDuration
                        easingCurve: StockCurve.QuarticOut
                    }
                ]

                layout: StackLayout {
                    orientation: LayoutOrientation.TopToBottom
                }

                Label {
                    text: mainPage.profileMenuProfileName()
                    leftMargin: 18
                    rightMargin: 18
                    preferredWidth: mainPage.profileMenuWidth - 36
                    topMargin: 12
                    bottomMargin: 10
                    multiline: false
                    textStyle.color: Color.create("#b8c4ca")
                    textStyle.fontSize: FontSize.XSmall
                    textStyle.fontWeight: FontWeight.Bold
                }

                ListView {
                    id: profileMenuList
                    property variant pageRoot: mainPage
                    objectName: "profileMenuList"
                    enabled: mainPage.profileMenuOpen
                    focusPolicy: FocusPolicy.KeyAndTouch
                    horizontalAlignment: HorizontalAlignment.Fill
                    verticalAlignment: VerticalAlignment.Top
                    leftPadding: 0
                    rightPadding: 0
                    preferredWidth: mainPage.profileMenuWidth
                    minWidth: mainPage.profileMenuWidth
                    maxWidth: mainPage.profileMenuWidth
                    preferredHeight: mainPage.profileMenuItemHeight *
                                     mainPage.profileMenuActionCount

                    layout: StackListLayout {
                    }

                    dataModel: ArrayDataModel {
                        id: profileMenuModel
                    }

                    function itemType(data, indexPath) {
                        return ""
                    }

                    listItemComponents: [
                        ListItemComponent {
                            type: ""

                            Container {
                                id: menuItemRoot
                                horizontalAlignment: HorizontalAlignment.Fill
                                preferredHeight: menuItemRoot.ListItem.view.pageRoot.profileMenuItemHeight
                                preferredWidth: menuItemRoot.ListItem.view.pageRoot.profileMenuWidth
                                minWidth: menuItemRoot.ListItem.view.pageRoot.profileMenuWidth
                                maxWidth: menuItemRoot.ListItem.view.pageRoot.profileMenuWidth
                                background: menuItemRoot.ListItem.view.pageRoot.profileMenuFocusIndex ===
                                            Number(menuItemRoot.ListItem.indexPath[0]) ?
                                            Color.create("#0b83a8") : Color.Black

                                layout: DockLayout {
                                }

                                Container {
                                    horizontalAlignment: HorizontalAlignment.Left
                                    verticalAlignment: VerticalAlignment.Bottom
                                    preferredWidth: menuItemRoot.ListItem.view.pageRoot.profileMenuWidth
                                    minWidth: menuItemRoot.ListItem.view.pageRoot.profileMenuWidth
                                    maxWidth: menuItemRoot.ListItem.view.pageRoot.profileMenuWidth
                                    preferredHeight: 1
                                    background: Color.create("#202020")
                                }

                                Container {
                                    horizontalAlignment: HorizontalAlignment.Left
                                    verticalAlignment: VerticalAlignment.Center
                                    preferredWidth: menuItemRoot.ListItem.view.pageRoot.profileMenuWidth
                                    minWidth: menuItemRoot.ListItem.view.pageRoot.profileMenuWidth
                                    maxWidth: menuItemRoot.ListItem.view.pageRoot.profileMenuWidth
                                    leftPadding: 18
                                    rightPadding: 18

                                    layout: StackLayout {
                                        orientation: LayoutOrientation.LeftToRight
                                    }

                                    ImageView {
                                        imageSource: ListItemData.icon
                                        preferredWidth: 42
                                        preferredHeight: 42
                                        verticalAlignment: VerticalAlignment.Center
                                        scalingMethod: ScalingMethod.AspectFit
                                    }

                                    Label {
                                        text: ListItemData.title
                                        leftMargin: 18
                                        verticalAlignment: VerticalAlignment.Center
                                        multiline: false
                                        textStyle.color: Color.White
                                        textStyle.fontSize: FontSize.Medium
                                    }
                                }
                            }
                        }
                    ]

                    onTriggered: {
                        mainPage.activateProfileMenuActionAtIndexPath(indexPath)
                    }

                    onSelectionChanged: {
                        if (selected && indexPath.length > 0) {
                            mainPage.setProfileMenuFocusIndex(Number(indexPath[0]))
                        }
                    }

                    onActivationChanged: {
                        if (indexPath.length > 0) {
                            mainPage.setProfileMenuFocusIndex(Number(indexPath[0]))
                        }
                    }

                    onVisibleChanged: {
                        if (visible) {
                            mainPage.focusProfileMenu()
                        }
                    }
                }
            }
        }

        Container {
            id: rdpView
            objectName: "rdpView"
            visible: mainPage.rdpViewVisible
            horizontalAlignment: HorizontalAlignment.Fill
            verticalAlignment: VerticalAlignment.Fill
            background: Color.Black
            layout: DockLayout {
            }

            Container {
                id: rdpFocusSink
                objectName: "rdpFocusSink"
                // Invisible focus target that keeps hardware keys and trackpad
                // events routed while the native RDP screen window renders frames.
                horizontalAlignment: HorizontalAlignment.Left
                verticalAlignment: VerticalAlignment.Top
                preferredWidth: 1
                preferredHeight: 1
                translationX: -32
                translationY: -32
                opacity: 0.0
                focusPolicy: FocusPolicy.KeyAndTouch
                focusAutoShow: FocusAutoShow.None

                onFocusedChanged: {
                    profileStore.log("rdp_focus_sink_focused=" +
                                     (focused ? "true" : "false"))
                }
            }

            ForeignWindowControl {
                id: rdpNativeWindow
                objectName: "rdpNativeWindow"
                windowId: "BB10RDP_NATIVE_RDP"
                visible: mainPage.rdpViewVisible &&
                         rdpController.nativeViewReady &&
                         rdpController.hasFrame
                updatedProperties: WindowProperty.Position |
                                   WindowProperty.Size |
                                   WindowProperty.SourceSize |
                                   WindowProperty.Visible
                implicitLayoutAnimationsEnabled: false
                horizontalAlignment: HorizontalAlignment.Fill
                verticalAlignment: VerticalAlignment.Fill
                preferredWidth: 720
                preferredHeight: 720
            }

            ImageView {
                id: rdpFrame
                image: rdpController.frameImage
                visible: !rdpController.nativeViewReady ||
                         !rdpController.hasFrame
                scalingMethod: ScalingMethod.AspectFit
                implicitLayoutAnimationsEnabled: false
                horizontalAlignment: HorizontalAlignment.Fill
                verticalAlignment: VerticalAlignment.Fill
            }

            Container {
                id: rdpTouchSurface
                objectName: "rdpTouchSurface"
                visible: mainPage.rdpViewVisible
                enabled: visible
                implicitLayoutAnimationsEnabled: false
                horizontalAlignment: HorizontalAlignment.Fill
                verticalAlignment: VerticalAlignment.Fill
                background: Color.Transparent

                onTouch: {
                    if (mainPage.pinchScrollActive) {
                        return
                    }

                    if (event.touchType == TouchType.Down) {
                        rdpController.qmlPointerDown(event.localX, event.localY,
                                                     mainPage.rdpFrameWidth,
                                                     mainPage.rdpFrameHeight)
                    } else if (event.touchType == TouchType.Move) {
                        rdpController.qmlPointerMove(event.localX, event.localY,
                                                     mainPage.rdpFrameWidth,
                                                     mainPage.rdpFrameHeight)
                    } else if (event.touchType == TouchType.Up) {
                        rdpController.qmlPointerUp(event.localX, event.localY,
                                                   mainPage.rdpFrameWidth,
                                                   mainPage.rdpFrameHeight)
                    } else if (event.touchType == TouchType.Cancel) {
                        rdpController.qmlPointerCancel()
                    }
                }

                attachedObjects: [
                    LayoutUpdateHandler {
                        onLayoutFrameChanged: {
                            mainPage.rdpFrameWidth = Math.max(1, layoutFrame.width)
                            mainPage.rdpFrameHeight = Math.max(1, layoutFrame.height)
                        }
                    }
                ]

                gestureHandlers: [
                    PinchHandler {
                        onPinchStarted: {
                            mainPage.beginPinchScroll(event)
                        }

                        onPinchUpdated: {
                            mainPage.updatePinchScroll(event)
                        }

                        onPinchEnded: {
                            mainPage.endPinchScroll()
                        }

                        onPinchCancelled: {
                            mainPage.endPinchScroll()
                        }
                    }
                ]
            }

            Container {
                id: pointerCrosshair
                visible: !rdpController.nativeViewReady &&
                         rdpController.hasFrame && rdpController.pointerVisible
                enabled: false
                implicitLayoutAnimationsEnabled: false
                horizontalAlignment: HorizontalAlignment.Left
                verticalAlignment: VerticalAlignment.Top
                preferredWidth: 24
                preferredHeight: 24
                translationX: Math.round(mainPage.pointerScreenX() - 12)
                translationY: Math.round(mainPage.pointerScreenY() - 12)
                layout: AbsoluteLayout {
                }

                Container {
                    implicitLayoutAnimationsEnabled: false
                    layoutProperties: AbsoluteLayoutProperties {
                        positionX: 0.5
                        positionY: 10
                    }
                    preferredWidth: 23
                    preferredHeight: 4
                    background: Color.Black
                }

                Container {
                    implicitLayoutAnimationsEnabled: false
                    layoutProperties: AbsoluteLayoutProperties {
                        positionX: 10
                        positionY: 0.5
                    }
                    preferredWidth: 4
                    preferredHeight: 23
                    background: Color.Black
                }

                Container {
                    implicitLayoutAnimationsEnabled: false
                    layoutProperties: AbsoluteLayoutProperties {
                        positionX: 3.5
                        positionY: 11
                    }
                    preferredWidth: 17
                    preferredHeight: 2
                    background: Color.White
                }

                Container {
                    implicitLayoutAnimationsEnabled: false
                    layoutProperties: AbsoluteLayoutProperties {
                        positionX: 11
                        positionY: 3.5
                    }
                    preferredWidth: 2
                    preferredHeight: 17
                    background: Color.White
                }
            }

            Container {
                id: modifierOverlay
                visible: false
                horizontalAlignment: HorizontalAlignment.Right
                verticalAlignment: VerticalAlignment.Top
                topPadding: 10
                rightPadding: 10

                layout: StackLayout {
                    orientation: LayoutOrientation.LeftToRight
                }

                Container {
                    visible: rdpController.modifierShiftActive &&
                             !rdpController.modifierSymActive &&
                             !rdpController.modifierAltActive
                    preferredWidth: 36
                    preferredHeight: 36
                    background: Color.create("#111111")
                    layout: AbsoluteLayout {
                    }

                    Container {
                        layoutProperties: AbsoluteLayoutProperties {
                            positionX: 16
                            positionY: 7
                        }
                        preferredWidth: 4
                        preferredHeight: 4
                        background: Color.White
                    }

                    Container {
                        layoutProperties: AbsoluteLayoutProperties {
                            positionX: 12
                            positionY: 11
                        }
                        preferredWidth: 12
                        preferredHeight: 4
                        background: Color.White
                    }

                    Container {
                        layoutProperties: AbsoluteLayoutProperties {
                            positionX: 8
                            positionY: 15
                        }
                        preferredWidth: 20
                        preferredHeight: 4
                        background: Color.White
                    }

                    Container {
                        layoutProperties: AbsoluteLayoutProperties {
                            positionX: 16
                            positionY: 18
                        }
                        preferredWidth: 4
                        preferredHeight: 12
                        background: Color.White
                    }
                }

                Container {
                    visible: rdpController.modifierSymActive
                    preferredWidth: 36
                    preferredHeight: 36
                    background: Color.create("#111111")

                    Label {
                        text: "S"
                        horizontalAlignment: HorizontalAlignment.Center
                        verticalAlignment: VerticalAlignment.Center
                        textStyle.color: Color.White
                        textStyle.fontSize: FontSize.Large
                        textStyle.fontWeight: FontWeight.Bold
                    }
                }

                Container {
                    visible: rdpController.modifierAltActive
                    preferredWidth: 36
                    preferredHeight: 36
                    leftMargin: rdpController.modifierSymActive ? 6 : 0
                    background: Color.create("#111111")

                    Label {
                        text: "A"
                        horizontalAlignment: HorizontalAlignment.Center
                        verticalAlignment: VerticalAlignment.Center
                        textStyle.color: Color.White
                        textStyle.fontSize: FontSize.Large
                        textStyle.fontWeight: FontWeight.Bold
                    }
                }
            }

            Container {
                visible: !rdpController.hasFrame
                horizontalAlignment: HorizontalAlignment.Center
                verticalAlignment: VerticalAlignment.Center
                leftPadding: 24
                rightPadding: 24
                layout: StackLayout {
                    orientation: LayoutOrientation.TopToBottom
                }

                ActivityIndicator {
                    running: !rdpController.hasFrame
                    horizontalAlignment: HorizontalAlignment.Center
                    preferredWidth: 48
                    preferredHeight: 48
                }

                Label {
                    text: rdpController.status
                    multiline: true
                    textStyle.color: Color.White
                    textStyle.fontSize: FontSize.Small
                    horizontalAlignment: HorizontalAlignment.Center
                    textStyle.textAlign: TextAlign.Center
                }
            }
        }
    }

    function trimText(value) {
        return String(value).replace(/^\s+|\s+$/g, "")
    }

    function profileValue(profile, key, fallback) {
        var value = profile[key]
        if (value === undefined || value === null || String(value).length === 0) {
            return fallback
        }
        return String(value)
    }

    function createDisplayProfile(profile) {
        var host = trimText(profileValue(profile, "host", ""))
        var port = trimText(profileValue(profile, "port", "3389"))
        var user = trimText(profileValue(profile, "username", ""))
        var scale = trimText(profileValue(profile, "scale", "150"))
        var profileName = trimText(profileValue(profile, "name", host))

        if (port.length === 0) {
            port = "3389"
        }
        if (scale.length === 0) {
            scale = "150"
        }

        return {
            name: profileName.length > 0 ? profileName : host,
            host: host,
            port: port,
            username: user,
            domain: profileValue(profile, "domain", ""),
            password: profileValue(profile, "password", ""),
            width: profileValue(profile, "width", "720"),
            height: profileValue(profile, "height", "720"),
            scale: scale,
            hostLine: host + ":" + port,
            userLine: (user.length > 0 ? user : "No user") + " / " + scale + "%",
            focused: false,
            flash: false
        }
    }

    function loadProfiles() {
        pcModel.clear()
        mainPage.focusedProfileIndex = -1
        mainPage.selectedProfileIndex = -1
        mainPage.profileMenuProfileIndex = -1
        mainPage.profileMenuFocusIndex = -1
        mainPage.touchSelectOnlyIndex = -1
        mainPage.profileMenuOpen = false
        var profiles = profileStore.loadProfiles()
        for (var i = 0; i < profiles.length; ++i) {
            pcModel.append(createDisplayProfile(profiles[i]))
        }
        if (pcModel.size() > 0) {
            mainPage.setFocusedProfileIndex(0)
        }
        profileStore.log("grid_profiles_loaded count=" + pcModel.size())
    }

    function exportProfiles() {
        var profiles = []
        for (var i = 0; i < pcModel.size(); ++i) {
            var item = pcModel.value(i)
            profiles.push({
                name: item.name,
                host: item.host,
                port: item.port,
                username: item.username,
                domain: item.domain,
                password: item.password,
                width: item.width,
                height: item.height,
                scale: item.scale
            })
        }
        return profiles
    }

    function saveProfiles() {
        profileStore.saveProfiles(exportProfiles())
    }

    function isValidProfileIndex(index) {
        return index >= 0 && index < pcModel.size()
    }

    function setSelectedProfileIndex(index) {
        if (!mainPage.isValidProfileIndex(index)) {
            mainPage.selectedProfileIndex = -1
            return
        }

        mainPage.selectedProfileIndex = index
    }

    function setProfileFocused(index, enabled) {
        if (!mainPage.isValidProfileIndex(index)) {
            return
        }

        var item = pcModel.value(index)
        if (item.focused === enabled) {
            return
        }

        item.focused = enabled
        pcModel.replace(index, item)
    }

    function syncGridSelection(index) {
        if (!mainPage.isValidProfileIndex(index)) {
            return
        }

        mainPage.syncingGridSelection = true
        pcGrid.clearSelection()
        pcGrid.select([ index ], true)
        mainPage.syncingGridSelection = false
        var selected = mainPage.indexFromIndexPath(pcGrid.selected())
        profileStore.log("profile_grid_select_sync index=" + index +
                         " selected=" + selected)
    }

    function setFocusedProfileIndex(index, syncGridSelection) {
        if (!mainPage.isValidProfileIndex(index)) {
            return
        }

        if (syncGridSelection === undefined) {
            syncGridSelection = false
        }

        var changed = mainPage.focusedProfileIndex !== index
        if (!changed) {
            mainPage.selectedProfileIndex = index
            return
        }

        if (mainPage.isValidProfileIndex(mainPage.focusedProfileIndex) &&
                mainPage.focusedProfileIndex !== index) {
            mainPage.setProfileFocused(mainPage.focusedProfileIndex, false)
        }
        mainPage.setProfileFocused(index, true)
        profileStore.log("profile_focus index=" + index +
                         " name=\"" + pcModel.value(index).name + "\"")
        mainPage.focusedProfileIndex = index
        mainPage.selectedProfileIndex = index
        if (syncGridSelection && !mainPage.syncingGridSelection &&
                mainPage.indexFromIndexPath(pcGrid.selected()) !== index) {
            mainPage.syncGridSelection(index)
        }
    }

    function moveProfileFocus(deltaColumns, deltaRows) {
        if (mainPage.rdpViewVisible || mainPage.profileMenuOpen || pcModel.size() === 0) {
            return
        }

        var index = mainPage.currentGridProfileIndex()
        if (index < 0) {
            index = 0
        }

        var columns = mainPage.profileGridColumns
        var row = Math.floor(index / columns)
        var column = index % columns
        var maxIndex = pcModel.size() - 1
        var maxRow = Math.floor(maxIndex / columns)

        if (deltaColumns < 0) {
            column = Math.max(0, column - 1)
        } else if (deltaColumns > 0) {
            column = Math.min(columns - 1, column + 1)
        }

        if (deltaRows < 0) {
            row = Math.max(0, row - 1)
        } else if (deltaRows > 0) {
            row = Math.min(maxRow, row + 1)
        }

        var nextIndex = Math.min((row * columns) + column, maxIndex)
        mainPage.touchSelectOnlyIndex = -1
        mainPage.setFocusedProfileIndex(nextIndex)
    }

    function indexFromIndexPath(indexPath) {
        if (indexPath && indexPath.length > 0) {
            var index = Number(indexPath[0])
            if (mainPage.isValidProfileIndex(index)) {
                return index
            }
        }
        return -1
    }

    function currentGridProfileIndex() {
        if (mainPage.isValidProfileIndex(mainPage.focusedProfileIndex)) {
            return mainPage.focusedProfileIndex
        }
        if (mainPage.isValidProfileIndex(mainPage.selectedProfileIndex)) {
            return mainPage.selectedProfileIndex
        }
        var selected = mainPage.indexFromIndexPath(pcGrid.selected())
        if (selected >= 0) {
            return selected
        }
        return pcModel.size() === 1 ? 0 : -1
    }

    function resolveMenuProfileIndex(index) {
        if (mainPage.isValidProfileIndex(index)) {
            return Number(index)
        }
        return mainPage.currentGridProfileIndex()
    }

    function ensureMenuProfileSelected(index) {
        index = mainPage.resolveMenuProfileIndex(index)
        if (index < 0) {
            profileStore.log("profile_menu_no_target focused=" +
                             mainPage.focusedProfileIndex +
                             " selected=" + mainPage.selectedProfileIndex +
                             " grid_selected=" +
                             mainPage.indexFromIndexPath(pcGrid.selected()))
            return false
        }

        mainPage.profileMenuProfileIndex = index
        mainPage.setFocusedProfileIndex(index)
        profileStore.log("profile_menu_target index=" + index +
                         " name=\"" + pcModel.value(index).name + "\"")
        return true
    }

    function hasMenuProfile() {
        return mainPage.isValidProfileIndex(mainPage.profileMenuProfileIndex)
    }

    function profileNameAt(index) {
        if (!mainPage.isValidProfileIndex(index)) {
            return ""
        }
        return pcModel.value(index).name
    }

    function profileMenuProfileName() {
        if (!mainPage.hasMenuProfile()) {
            return ""
        }
        return mainPage.profileNameAt(mainPage.profileMenuProfileIndex)
    }

    function populateProfileMenuModel() {
        profileMenuModel.clear()
        profileMenuModel.append({
            title: "Modify",
            action: "modify",
            icon: "asset:///icons/ic_modify.png"
        })
        profileMenuModel.append({
            title: "Delete",
            action: "delete",
            icon: "asset:///icons/ic_delete.png"
        })
    }

    function playProfileMenuOpenAnimation() {
        profileMenuScrimFadeIn.stop()
        profileMenuPanelSlideIn.stop()
        profileMenuScrimFadeIn.play()
        profileMenuPanelSlideIn.play()
    }

    function isValidProfileMenuIndex(index) {
        return index >= 0 && index < profileMenuModel.size()
    }

    function profileMenuIndexFromIndexPath(indexPath) {
        if (indexPath && indexPath.length > 0) {
            var index = Number(indexPath[0])
            if (mainPage.isValidProfileMenuIndex(index)) {
                return index
            }
        }
        return -1
    }

    function setProfileMenuFocusIndex(index) {
        if (!mainPage.isValidProfileMenuIndex(index)) {
            mainPage.profileMenuFocusIndex = -1
            return
        }
        mainPage.profileMenuFocusIndex = Number(index)
    }

    function focusProfileMenu() {
        if (!mainPage.profileMenuOpen || profileMenuModel.size() === 0) {
            return
        }

        profileMenuList.requestFocus()
        profileMenuList.clearSelection()
        profileMenuList.select([ 0 ], true)
        mainPage.setProfileMenuFocusIndex(0)
    }

    function openProfileMenu() {
        mainPage.openProfileMenuForIndex(-1)
    }

    function openProfileMenuForIndex(index) {
        if (mainPage.profileMenuOpen) {
            mainPage.closeProfileMenu()
            return
        }

        if (mainPage.rdpViewVisible || !mainPage.ensureMenuProfileSelected(index)) {
            return
        }

        mainPage.populateProfileMenuModel()
        mainPage.setProfileMenuFocusIndex(-1)
        mainPage.profileMenuOpen = true
        profileMenuFocusTimer.restart()
        profileStore.log("profile_menu_open index=" + mainPage.profileMenuProfileIndex +
                         " name=\"" + mainPage.profileMenuProfileName() + "\"")
    }

    function closeProfileMenu(restoreGridFocus) {
        if (!mainPage.profileMenuOpen) {
            return
        }

        mainPage.profileMenuOpen = false
        mainPage.profileMenuProfileIndex = -1
        mainPage.setProfileMenuFocusIndex(-1)
        profileMenuList.clearSelection()
        if (restoreGridFocus === undefined || restoreGridFocus) {
            pcGrid.requestFocus()
        }
    }

    function handleDeviceBack() {
        if (mainPage.profileMenuOpen) {
            mainPage.closeProfileMenu()
            profileStore.log("profile_menu_closed_by_back")
            return true
        }

        return false
    }

    function activateProfileMenuActionAtIndexPath(indexPath) {
        var menuIndex = mainPage.profileMenuIndexFromIndexPath(indexPath)
        if (!mainPage.isValidProfileMenuIndex(menuIndex)) {
            return
        }

        mainPage.setProfileMenuFocusIndex(menuIndex)
        var item = profileMenuModel.value(menuIndex)
        mainPage.activateProfileMenuAction(item.action)
    }

    function activateProfileMenuAction(action) {
        var index = mainPage.profileMenuProfileIndex
        if (!mainPage.isValidProfileIndex(index)) {
            return
        }

        mainPage.closeProfileMenu(false)
        if (action === "modify") {
            mainPage.openModifySheetForIndex(index)
        } else if (action === "delete") {
            mainPage.confirmDeleteProfileAtIndex(index)
        }
    }

    function setScaleSelection(scale) {
        var value = String(scale)
        var scales = [ "100", "125", "150", "175", "200", "225", "250" ]
        for (var i = 0; i < scales.length; ++i) {
            if (scales[i] === value) {
                scaleDropDown.selectedIndex = i
                return
            }
        }
        scaleDropDown.selectedIndex = 2
    }

    function fillAddFields(profile) {
        nameField.text = profileValue(profile, "name", "")
        serverField.text = profileValue(profile, "host", "")
        portField.text = profileValue(profile, "port", "3389")
        userField.text = profileValue(profile, "username", "")
        domainField.text = profileValue(profile, "domain", "")
        passwordField.text = profileValue(profile, "password", "")
        mainPage.setScaleSelection(profileValue(profile, "scale", "150"))
    }

    function profileFromFields() {
        var host = trimText(serverField.text)
        if (host.length === 0) {
            serverField.requestFocus()
            return null
        }

        var port = trimText(portField.text)
        if (port.length === 0) {
            port = "3389"
        }

        var profileName = trimText(nameField.text)
        if (profileName.length === 0) {
            profileName = host
        }

        var scale = String(scaleDropDown.selectedValue)
        if (scale.length === 0) {
            scale = "100"
        }

        return {
            name: profileName,
            host: host,
            port: port,
            username: trimText(userField.text),
            domain: trimText(domainField.text),
            password: passwordField.text,
            width: "720",
            height: "720",
            scale: scale
        }
    }

    function openRdpProfile(profile) {
        mainPage.sessionNotice = ""
        if (mainPage.isValidProfileIndex(mainPage.selectedProfileIndex)) {
            mainPage.focusedProfileIndex = mainPage.selectedProfileIndex
        }
        mainPage.rdpViewVisible = true
        rdpController.setViewOpen(true)
        rdpFocusSink.requestFocus()
        profileStore.log("rdp_focus_requested focused=" +
                         (rdpFocusSink.focused ? "true" : "false"))
        if (!rdpController.connectToProfile(profile)) {
            profileStore.log("rdp_start_failed host=\"" + profile.host + "\"")
        }
    }

    function closeRdpView() {
        rdpController.disconnectSession()
        rdpController.setViewOpen(false)
        mainPage.rdpViewVisible = false
        mainPage.profileMenuOpen = false
        mainPage.profileMenuProfileIndex = -1
        pcGrid.requestFocus()
    }

    function rdpImageRect() {
        var viewWidth = Math.max(1, mainPage.rdpFrameWidth)
        var viewHeight = Math.max(1, mainPage.rdpFrameHeight)
        var frameWidth = Math.max(1, rdpController.frameWidth)
        var frameHeight = Math.max(1, rdpController.frameHeight)
        var frameAspect = frameWidth / frameHeight
        var viewAspect = viewWidth / viewHeight
        var imageWidth = viewWidth
        var imageHeight = viewHeight
        var offsetX = 0
        var offsetY = 0

        if (viewAspect > frameAspect) {
            imageHeight = viewHeight
            imageWidth = imageHeight * frameAspect
            offsetX = (viewWidth - imageWidth) * 0.5
        } else {
            imageWidth = viewWidth
            imageHeight = imageWidth / frameAspect
            offsetY = (viewHeight - imageHeight) * 0.5
        }

        return {
            x: offsetX,
            y: offsetY,
            width: imageWidth,
            height: imageHeight
        }
    }

    function pointerScreenX() {
        var rect = mainPage.rdpImageRect()
        return rect.x + (rdpController.pointerNormX * rect.width)
    }

    function pointerScreenY() {
        var rect = mainPage.rdpImageRect()
        return rect.y + (rdpController.pointerNormY * rect.height)
    }

    function beginPinchScroll(event) {
        rdpController.qmlPointerCancel()
        mainPage.pinchScrollActive = true
        mainPage.pinchScrollLogCounter = 0
        mainPage.pinchScrollLastX = event.midPointX
        mainPage.pinchScrollLastY = event.midPointY
        mainPage.pinchScrollIgnoreFirstUpdate = true
        rdpController.qmlScrollBegin(event.midPointX, event.midPointY)
        profileStore.log("pinch_scroll_begin midpoint=" +
                         event.midPointX.toFixed(2) + "," +
                         event.midPointY.toFixed(2))
    }

    function updatePinchScroll(event) {
        if (!mainPage.pinchScrollActive) {
            mainPage.beginPinchScroll(event)
            return
        }

        var deltaX = event.midPointX - mainPage.pinchScrollLastX
        var deltaY = event.midPointY - mainPage.pinchScrollLastY
        mainPage.pinchScrollLastX = event.midPointX
        mainPage.pinchScrollLastY = event.midPointY
        if (mainPage.pinchScrollIgnoreFirstUpdate) {
            mainPage.pinchScrollIgnoreFirstUpdate = false
            return
        }
        rdpController.qmlScrollMove(deltaX, deltaY)
        mainPage.pinchScrollLogCounter++
        if ((mainPage.pinchScrollLogCounter % 32) == 1) {
            profileStore.log("pinch_scroll_update dx=" +
                             deltaX.toFixed(2) + " dy=" +
                             deltaY.toFixed(2) + " midpoint=" +
                             event.midPointX.toFixed(2) + "," +
                             event.midPointY.toFixed(2))
        }
    }

    function endPinchScroll() {
        if (!mainPage.pinchScrollActive) {
            return
        }

        rdpController.qmlScrollEnd()
        mainPage.pinchScrollActive = false
        mainPage.pinchScrollLastX = 0
        mainPage.pinchScrollLastY = 0
        mainPage.pinchScrollLogCounter = 0
        mainPage.pinchScrollIgnoreFirstUpdate = false
        profileStore.log("pinch_scroll_end")
    }

    function setProfileFlash(index, enabled) {
        if (index < 0 || index >= pcModel.size()) {
            return
        }

        var item = pcModel.value(index)
        item.flash = enabled
        pcModel.replace(index, item)
    }

    function flashProfile(index) {
        if (mainPage.flashingIndex >= 0 && mainPage.flashingIndex !== index) {
            mainPage.setProfileFlash(mainPage.flashingIndex, false)
        }

        mainPage.flashingIndex = index
        mainPage.setProfileFlash(index, true)
        flashTimer.restart()
    }

    function clearAddFields() {
        nameField.text = ""
        serverField.text = ""
        portField.text = "3389"
        userField.text = ""
        domainField.text = ""
        passwordField.text = ""
        mainPage.setScaleSelection("150")
    }

    function openAddSheet() {
        if (mainPage.rdpViewVisible) {
            return
        }

        mainPage.editingProfileIndex = -1
        mainPage.closeProfileMenu(false)
        mainPage.clearAddFields()
        profileStore.log("add_sheet_open")
        addSheet.open()
        serverField.requestFocus()
    }

    function openModifySheetForIndex(index) {
        index = mainPage.resolveMenuProfileIndex(index)
        if (mainPage.rdpViewVisible || !mainPage.isValidProfileIndex(index)) {
            return
        }

        mainPage.setFocusedProfileIndex(index)
        mainPage.editingProfileIndex = index
        mainPage.fillAddFields(pcModel.value(mainPage.editingProfileIndex))
        mainPage.closeProfileMenu(false)
        profileStore.log("modify_sheet_open index=" + mainPage.editingProfileIndex +
                         " name=\"" + mainPage.profileNameAt(index) + "\"")
        addSheet.open()
        serverField.requestFocus()
    }

    function openModifySheetForSelectedProfile() {
        mainPage.openModifySheetForIndex(mainPage.currentGridProfileIndex())
    }

    function submitProfile() {
        if (mainPage.editingProfileIndex >= 0) {
            mainPage.modifyProfile()
        } else {
            mainPage.addProfile()
        }
    }

    function addProfile() {
        var profile = mainPage.profileFromFields()
        if (profile === null) {
            return
        }

        pcModel.append(createDisplayProfile(profile))
        mainPage.setFocusedProfileIndex(pcModel.size() - 1)
        mainPage.saveProfiles()
        profileStore.log("profile_added name=\"" + profile.name + "\" host=\"" +
                         profile.host + "\" scale=" + profile.scale)

        addSheet.close()
        pcGrid.requestFocus()
    }

    function modifyProfile() {
        if (!mainPage.isValidProfileIndex(mainPage.editingProfileIndex)) {
            return
        }

        var profile = mainPage.profileFromFields()
        if (profile === null) {
            return
        }

        var updated = createDisplayProfile(profile)
        pcModel.replace(mainPage.editingProfileIndex, updated)
        mainPage.setFocusedProfileIndex(mainPage.editingProfileIndex)
        mainPage.saveProfiles()
        profileStore.log("profile_modified index=" + mainPage.editingProfileIndex +
                         " name=\"" + profile.name + "\" host=\"" + profile.host +
                         "\" scale=" + profile.scale)

        mainPage.editingProfileIndex = -1
        addSheet.close()
        pcGrid.requestFocus()
    }

    function confirmDeleteProfileAtIndex(index) {
        index = mainPage.resolveMenuProfileIndex(index)
        if (!mainPage.isValidProfileIndex(index)) {
            return
        }

        mainPage.setFocusedProfileIndex(index)
        mainPage.deleteProfileIndex = index
        deleteProfileDialog.body = pcModel.value(mainPage.deleteProfileIndex).name +
                                   "\uc744 \uc0ad\uc81c\ud558\uc2dc\uaca0\uc2b5\ub2c8\uae4c?"
        mainPage.closeProfileMenu(false)
        profileStore.log("profile_delete_confirm index=" + mainPage.deleteProfileIndex +
                         " name=\"" + pcModel.value(mainPage.deleteProfileIndex).name + "\"")
        deleteProfileDialog.show()
    }

    function confirmDeleteSelectedProfile() {
        mainPage.confirmDeleteProfileAtIndex(mainPage.currentGridProfileIndex())
    }

    function deleteProfileAt(index) {
        if (!mainPage.isValidProfileIndex(index)) {
            return
        }

        var name = pcModel.value(index).name
        pcModel.removeAt(index)
        if (pcModel.size() > 0) {
            mainPage.focusedProfileIndex = -1
            mainPage.selectedProfileIndex = -1
            mainPage.setFocusedProfileIndex(Math.min(index, pcModel.size() - 1))
        } else {
            mainPage.focusedProfileIndex = -1
            mainPage.selectedProfileIndex = -1
            mainPage.profileMenuProfileIndex = -1
            mainPage.profileMenuOpen = false
        }
        mainPage.saveProfiles()
        profileStore.log("profile_deleted index=" + index + " name=\"" + name + "\"")
        pcGrid.requestFocus()
    }

    attachedObjects: [
        Connections {
            target: rdpController

            onCloseViewRequested: {
                var closeStatus = rdpController.status
                mainPage.sessionNotice =
                        (closeStatus === "Disconnected" ||
                         closeStatus === "Disconnecting" ||
                         closeStatus === "Disconnecting...") ? "" : closeStatus
                rdpController.setViewOpen(false)
                mainPage.rdpViewVisible = false
                mainPage.profileMenuOpen = false
                mainPage.profileMenuProfileIndex = -1
                mainPage.profileMenuFocusIndex = -1
                pcGrid.requestFocus()
                if (mainPage.sessionNotice.length > 0) {
                    sessionNoticeTimer.restart()
                }
            }
        },

        SystemDialog {
            id: deleteProfileDialog
            title: "Delete PC"

            confirmButton.label: "\ud655\uc778"
            cancelButton.label: "\ucde8\uc18c"

            onFinished: {
                if (deleteProfileDialog.buttonSelection() == deleteProfileDialog.confirmButton) {
                    mainPage.deleteProfileAt(mainPage.deleteProfileIndex)
                }
                mainPage.deleteProfileIndex = -1
            }
        },

        Timer {
            id: sessionNoticeTimer
            interval: 5000
            repeat: false

            onTriggered: {
                mainPage.sessionNotice = ""
            }
        },

        Timer {
            id: profileMenuFocusTimer
            interval: 20
            repeat: false

            onTriggered: {
                mainPage.focusProfileMenu()
            }
        },

        Timer {
            id: flashTimer
            interval: 140
            repeat: false

            onTriggered: {
                mainPage.setProfileFlash(mainPage.flashingIndex, false)
                mainPage.flashingIndex = -1
            }
        },

        Sheet {
            id: addSheet

            Page {
                titleBar: TitleBar {
                    title: mainPage.editingProfileIndex >= 0 ? "Modify PC" : "Add PC"

                    dismissAction: ActionItem {
                        title: "Cancel"

                        onTriggered: {
                            mainPage.editingProfileIndex = -1
                            addSheet.close()
                            pcGrid.requestFocus()
                        }
                    }

                    acceptAction: ActionItem {
                        title: mainPage.editingProfileIndex >= 0 ? "Modify" : "Add"

                        onTriggered: {
                            mainPage.submitProfile()
                        }
                    }
                }

                Container {
                    horizontalAlignment: HorizontalAlignment.Fill
                    verticalAlignment: VerticalAlignment.Fill
                    background: Color.create("#0b0f14")

                    ScrollView {
                        horizontalAlignment: HorizontalAlignment.Fill
                        verticalAlignment: VerticalAlignment.Fill

                        Container {
                            horizontalAlignment: HorizontalAlignment.Fill
                            leftPadding: 18
                            rightPadding: 18
                            topPadding: 14
                            bottomPadding: 24
                            background: Color.create("#0b0f14")

                            layout: StackLayout {
                                orientation: LayoutOrientation.TopToBottom
                            }

                            TextField {
                                id: nameField
                                hintText: "Profile name"
                                inputMode: TextFieldInputMode.Text
                            }

                            TextField {
                                id: serverField
                                hintText: "Server address"
                                inputMode: TextFieldInputMode.Url
                            }

                            TextField {
                                id: portField
                                hintText: "Port"
                                inputMode: TextFieldInputMode.NumbersAndPunctuation
                            }

                            TextField {
                                id: userField
                                hintText: "Username"
                                inputMode: TextFieldInputMode.Text
                            }

                            TextField {
                                id: domainField
                                hintText: "Domain"
                                inputMode: TextFieldInputMode.Text
                            }

                            TextField {
                                id: passwordField
                                hintText: "Password"
                                inputMode: TextFieldInputMode.Password
                            }

                            DropDown {
                                id: scaleDropDown
                                title: "Scale"
                                selectedIndex: 2

                                Option {
                                    text: "100%"
                                    value: "100"
                                }

                                Option {
                                    text: "125%"
                                    value: "125"
                                }

                                Option {
                                    text: "150%"
                                    value: "150"
                                    selected: true
                                }

                                Option {
                                    text: "175%"
                                    value: "175"
                                }

                                Option {
                                    text: "200%"
                                    value: "200"
                                }

                                Option {
                                    text: "225%"
                                    value: "225"
                                }

                                Option {
                                    text: "250%"
                                    value: "250"
                                }
                            }
                        }
                    }
                }
            }
        }
    ]
}
