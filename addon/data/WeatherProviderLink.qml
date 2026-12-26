import bb.cascades 1.4

Container {
    property string prefixMessage: qsTr("More at") + Retranslate.onLanguageChanged
    property string url: ""
    property int vertPadding: isPortrait ? deviceConfig.ptproviderLinkVertPadding : deviceConfig.lsproviderLinkVertPadding
    property int sidePadding: isPortrait ? deviceConfig.ptproviderLinkSidePadding : deviceConfig.lsproviderLinkSidePadding

    horizontalAlignment: HorizontalAlignment.Fill
    navigation.focusPolicy: NavigationFocusPolicy.Focusable
    navigation.defaultHighlightEnabled: false
    background: focused && navigation.wantsHighlight ? ui.palette.primaryDark : Color.Transparent

    accessibility: CustomA11yObject {
        role: A11yRole.Link
        name: qsTr("More at") + Retranslate.onLanguageChanged + " Open-Meteo.com"

        ComponentA11ySpecialization {
            onActivationRequested: {
                if (event.type == A11yComponentActivationType.Tap) {
                    openLink();
                }
            }
        }
    }

    layout: DockLayout {
    }

    Divider {
        accessibilityMode: A11yMode.Collapsed
        horizontalAlignment: HorizontalAlignment.Fill
    }

    Container {
        accessibilityMode: A11yMode.Collapsed
        horizontalAlignment: HorizontalAlignment.Center
        verticalAlignment: VerticalAlignment.Center
        layout: StackLayout {
            orientation: LayoutOrientation.LeftToRight
        }
        leftPadding: sidePadding
        topPadding: vertPadding
        rightPadding: sidePadding
        bottomPadding: vertPadding
        InfoLabel {
            translationX: 5
            translationY: -2
            text: prefixMessage
            fontSize: deviceConfig.providerLinkFontSize
            fontWeight: deviceConfig.providerLinkFontWeight
            verticalAlignment: VerticalAlignment.Center
        }
        InfoLabel {
            translationX: 5
            translationY: -2
            text: "Open-Meteo.com"
            fontSize: deviceConfig.providerLinkFontSize
            fontWeight: deviceConfig.providerLinkFontWeight
            verticalAlignment: VerticalAlignment.Center
        }
        ImageView {
            imageSource: "asset:///images/ic_browser.png"
            verticalAlignment: VerticalAlignment.Center
        }
    }

    gestureHandlers: [
        TapHandler {
            onTapped: {
                openLink();
            }
        }
    ]

    function openLink() {
        if (url != undefined && url != "") {
            Qt.openUrlExternally(uiController.decodedUrl(url));
        } else {
            uiController.logError("WeatherProviderLink: url is empty");
        }
    }
}