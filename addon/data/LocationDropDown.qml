import bb.cascades 1.4
import sys.weather 1.0

Container {
    id: rootContainer
    property bool opened: false
    property int maxDisplayedItems: 3
    property int expandedListHeight: opened ? locationListView.preferredHeight : 0
    property bool refreshing: locationManager.focusedLocationIsRefreshing
    property string objectNameBase: "location"
    property variant focusedLocation: locationManager.focusedLocation
    signal visiblityChanged(bool visible)

    onFocusedLocationChanged: {
        if (opened) {
            opened = false;
        }
    }

    onVisiblityChanged: {
        if (!visible && opened) {
            opened = false;
        }
    }

    horizontalAlignment: HorizontalAlignment.Fill

    Container {
        navigation.focusPolicy: NavigationFocusPolicy.Focusable
        navigation.defaultHighlightEnabled: false
        background: focused && navigation.wantsHighlight ? ui.palette.primaryDark : Color.Transparent
        locallyFocused: !rootContainer.opened

        accessibility: CustomA11yObject {
            role: A11yRole.DropDown
            name: qsTr("Select Location") + Retranslate.onLanguageChanged

            state.expandable: true
            state.expanded: opened

            ComponentA11ySpecialization {
                id: dropdownSpecializationObj
                objectName: "dropdownSpecializationObj"
                onActivationRequested: {
                    if ( event.type == A11yComponentActivationType.Tap ) {
                        rootContainer.opened = !rootContainer.opened;
                    }
                }
            }
        }

        leftPadding: deviceConfig.ptDDLeftPadding
        rightPadding: deviceConfig.ddRightPadding
        preferredHeight: deviceConfig.ddHeight
        minHeight: preferredHeight
        horizontalAlignment: HorizontalAlignment.Fill
        verticalAlignment: VerticalAlignment.Fill
        layout: StackLayout {
            orientation: LayoutOrientation.LeftToRight
        }

        Container {
            accessibilityMode: A11yMode.Collapsed
            horizontalAlignment: HorizontalAlignment.Left
            verticalAlignment: VerticalAlignment.Center
            layoutProperties: StackLayoutProperties {
                spaceQuota: 1
            }
            InfoLabel {
                text: "Open-Meteo.com"
                horizontalAlignment: HorizontalAlignment.Left
                fontSize: deviceConfig.ddFontSize
                fontWeight: deviceConfig.ddFontWeight
            }
            InfoLabel {
                objectName: rootContainer.objectNameBase + "focusedLocationName"
                horizontalAlignment: HorizontalAlignment.Left
                text: (locationManager.focusedLocation.admin == "") ? qsTr("%1, %2").arg(locationManager.focusedLocation.city).arg(locationManager.focusedLocation.countryCode) : qsTr("%1, %2, %3").arg(locationManager.focusedLocation.city).arg(locationManager.focusedLocation.admin).arg(locationManager.focusedLocation.countryCode)
                fontSize: deviceConfig.ddFontSize
                fontWeight: deviceConfig.ddFontWeight
                textStyle.color: deviceConfig.infoTextColor
                textStyle.textAlign: TextAlign.Left
            }
        }
        Container {
            accessibilityMode: A11yMode.Collapsed
            horizontalAlignment: HorizontalAlignment.Fill
            verticalAlignment: VerticalAlignment.Center

            layout: StackLayout {
                orientation: LayoutOrientation.LeftToRight
            }
            ActivityIndicator {
                id: spinner
                rightMargin: deviceConfig.ddSpinnerPadding
                horizontalAlignment: HorizontalAlignment.Left
                verticalAlignment: VerticalAlignment.Fill
                visible: running
            }
            ImageView {
                imageSource: "../images/cs_down.png"
                verticalAlignment: VerticalAlignment.Center
                horizontalAlignment: HorizontalAlignment.Right
                rotationZ: opened ? -180 : 0
            }
        }
        gestureHandlers: [
            TapHandler {
                onTapped: {
                    rootContainer.opened = !rootContainer.opened;
                }
            }
        ]
    }
    Container {
        accessibilityMode: rootContainer.opened ? A11yMode.Default : A11yMode.Collapsed
        accessibility: CustomA11yObject {
            role: A11yRole.ListBox
            state.selectable: true
            state.orientationVertical: true
        }
        horizontalAlignment: HorizontalAlignment.Fill
        ListView {
            id: locationListView
            property int focusedLoc: locationManager.focusedLocationIndex
            property variant deviceCfg: deviceConfig
            property alias objectNameBase: rootContainer.objectNameBase
            locallyFocused: rootContainer.opened
            preferredHeight: Math.min(locationManager.storedLocationsCount, maxDisplayedItems) * deviceConfig.ddItemHeight
            minHeight: preferredHeight
            maxHeight: preferredHeight
            visible: opened
            dataModel: locationManager.storedLocations
            navigation {
                // This is to limit the trackpad to be within the dropdown list, just like core dropdown
                upAllowed: false
                downAllowed: false
            }
            listItemComponents: [
                ListItemComponent {
                    LocationDropDownItem {
                        id: locDDItem
                        objectName: ListItem.view.objectNameBase + ListItem.indexInSection
                        showLbsIcon: ListItemData.lbsLocation
                    }
                }
            ]
            onTriggered: {
                opened = false;
                var selectedIndex = indexPath[0];
                if (selectedIndex != locationManager.focusedLocationIndex) {
                    locationManager.setFocusedLocationIndex(selectedIndex);
                }
            }
        }
    }
    function showSpinner() {
        spinner.start();
    }
    function hideSpinner() {
        spinner.stop();
    }
    onRefreshingChanged: {
        if (refreshing) {
            showSpinner();
        } else {
            hideSpinner();
        }
    }
    attachedObjects: [
        OrientationHandler {
            id: orientationHandler
            onOrientationAboutToChange: {
                rootContainer.opened = false;
            }
        }
    ]
    shortcuts: [
        DeviceShortcut {
            type: DeviceShortcuts.BackTap
            enabled: rootContainer.opened
            onTriggered: {
                rootContainer.opened = false;
            }
        }
    ]
}
