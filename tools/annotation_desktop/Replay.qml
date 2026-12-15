import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Rectangle {
    id: root
    color: "#fafbfc"
    property real detailRatio: detail.width/Math.max(1,detail.height)
    property int frame: 0
    property int total: 1
    property int serial: 0
    property int mask: 15
    property int eventIndex: 0
    property var eventNames: []
    property var stills: []
    property var hasLayers: []
    property string heading
    property string loopRange
    property string clipName
    property string clockText
    property string reviewText
    property string stateText
    property string modelText
    property bool running: false
    property real speed: 1
    property bool looping: false
    property int pad: width > 1400 ? 42 : 22
    property bool small: height < 750
    signal command(string name,int value)
    function enterView() { opening.restart() }
    NumberAnimation { id: opening; target: layout; property: "opacity"; from: 0.15; to: 1; duration: 240; easing.type: Easing.OutCubic }
    Timer {id: refresh; interval:100; onTriggered: if (root.visible && !running && serial) command("layers",0)}
    onDetailRatioChanged: refresh.restart()
    component LabelText: Text {
        color: "#172339"; font.family: "Noto Sans CJK SC"; font.pixelSize: small ? 14 : 16
        verticalAlignment: Text.AlignVCenter; elide: Text.ElideRight
    }
    component ActionButton: Button {
        id: button
        focusPolicy: Qt.NoFocus
        implicitHeight: 36
        implicitWidth: contentItem.implicitWidth+22
        background: Rectangle {
            radius: 5
            color: button.down ? "#dce6fa" : button.hovered || button.checked ? "#e9effb" : "transparent"
            Behavior on color { ColorAnimation {duration: 110} }
        }
        contentItem: LabelText {text: button.text; horizontalAlignment: Text.AlignHCenter; color: button.checked ? "#2059db" : "#263b56"}
    }
    component Rule: Rectangle {Layout.fillWidth: true; implicitHeight: 1; color: "#d2dae5"}
    ColumnLayout {
        id: layout
        anchors.fill: parent; anchors.leftMargin: pad; anchors.rightMargin: pad
        anchors.topMargin: 6; anchors.bottomMargin: small ? 10 : 20; spacing: small ? 5 : 10
        RowLayout {
            Layout.fillWidth: true; spacing: 16
            Image {source:"mark.svg"; sourceSize.width:30; sourceSize.height:30}
            LabelText {text:"逐影"; font.bold:true; font.pixelSize:22}
            LabelText {text:"案例回放    /    "+root.clipName; color:"#546171"; Layout.fillWidth:true}
            LabelText {text:"离线 · 只读"; color:"#2059db"}
            ActionButton {text:"标注工作台"; onClicked:command("edit",0)}
            ActionButton {text:"全屏  F11"; onClicked:command("screen",0)}
        }
        Rule {}
        RowLayout {
            Layout.fillWidth:true; spacing:22
            LabelText {text:heading; font.family:"Noto Serif CJK SC"; font.bold:true; font.pixelSize:small ? 26 : 34; Layout.maximumWidth:root.width*0.36}
            LabelText {text:stateText+"    /    "+reviewText; color:"#546171"; Layout.fillWidth:true}
            LabelText {text:"事件定位";color:"#65758b"}
            ComboBox {
                id: picker; model:eventNames; currentIndex:eventIndex; Layout.preferredWidth:228
                focusPolicy: Qt.NoFocus
                background: Rectangle {color:"white";border.color:"#d2dae5";radius:5}
                onActivated: index => command("event", index)
            }
            ActionButton {text:looping?"循环 "+loopRange:"区间循环"; checked:looping; onClicked:{looping=!looping; if(looping) command("event",eventIndex)}}
        }
        RowLayout {
            Layout.fillWidth:true; Layout.fillHeight:true; spacing:22
            Rectangle {
                Layout.fillHeight:true; Layout.fillWidth:true; Layout.minimumWidth:0
                color:"#edf0f4"; clip:true
                Image {anchors.fill:parent; source:serial?"image://frames/main/"+serial:""; cache:false; fillMode:Image.PreserveAspectFit}
                MouseArea {anchors.fill:parent;onClicked:command("play",0)}
            }
            ColumnLayout {
                Layout.preferredWidth: Math.round((root.width-2*pad)*0.34); Layout.maximumWidth: Math.round((root.width-2*pad)*0.34); Layout.fillHeight:true; spacing:small?4:8
                Rectangle {
                    id: detail
                    Layout.fillWidth:true; Layout.fillHeight:true; Layout.minimumHeight:60
                    color:"#10161d"
                    Image {anchors.fill:parent; source:serial?"image://frames/detail/"+serial:""; cache:false; fillMode:Image.PreserveAspectFit}
                    Rectangle {x:10;y:10;width:88;height:26;radius:3;color:"#cc101820"
                        LabelText {anchors.centerIn:parent;text:root.hasLayers.some(x=>x)?"局部对照":"本帧无框";color:"white";font.pixelSize:14}}
                }
                Repeater {
                    model:["人工确认","模型候选","辅助估计","干扰物"]
                    delegate: RowLayout {
                        required property int index
                        required property string modelData
                        Layout.fillWidth:true; spacing:10
                        Rectangle {implicitWidth:18;implicitHeight:4;color:["#009578","#d78b12","#438ce1","#e06944"][index]}
                        LabelText {text:modelData;font.weight:Font.Medium}
                        LabelText {text:!hasLayers[index]?"本帧无框":index===0?stateText:index===1?modelText:"已记录";color:"#637084";horizontalAlignment:Text.AlignRight;Layout.fillWidth:true}
                        Switch {
                            focusPolicy:Qt.NoFocus;checked:!!(mask & (1<<index));implicitHeight:small?23:30;implicitWidth:44
                            onClicked:{mask=mask^(1<<index);command("layers",0)}
                            indicator:Rectangle {width:36;height:19;y:(parent.height-height)/2;radius:10;color:parent.checked?"#235ad5":"#ccd4df"
                                Rectangle {x:parent.parent.checked?19:2;y:2;height:15;width:15;radius:8;color:"white";Behavior on x {NumberAnimation {duration:120}}}}
                        }
                    }
                }
            }
        }
        Slider {
            id:slider; Layout.fillWidth:true; implicitHeight:20; from:0;to:Math.max(1,total-1);stepSize:1
            value:frame; focusPolicy:Qt.NoFocus
            onPressedChanged: {if(pressed && running)command("play",0); if(!pressed)command("seek",Math.round(value))}
            ToolTip.visible:pressed; ToolTip.text:"第 "+(1+Math.round(value))+" 帧"
            background:Rectangle {x:slider.leftPadding;y:(slider.height-height)/2;width:slider.availableWidth;height:4;color:"#d5deed"
                Rectangle {width:slider.visualPosition*parent.width;height:4;color:"#2059db"}}
            handle:Rectangle {x:slider.leftPadding+slider.visualPosition*(slider.availableWidth-width);y:(slider.height-height)/2;width:14;height:14;radius:7;color:"#2059db"}
        }
        RowLayout {
            Layout.fillWidth:true; Layout.minimumHeight:110; Layout.preferredHeight:Math.min(184,root.height*0.185); Layout.maximumHeight:Math.min(184,root.height*0.185); spacing:20
            ColumnLayout {
                Layout.preferredWidth:224; Layout.maximumWidth:224; spacing:2
                RowLayout {
                    ActionButton {text:running?"暂停":"播放";checked:true;onClicked:command("play",0)
                        background:Rectangle {color:"#152339";radius:6}
                        contentItem:LabelText {text:running?"暂停":"播放";color:"white";horizontalAlignment:Text.AlignHCenter}}
                    LabelText {text:String(frame+1);font.pixelSize:28;font.bold:true}
                    LabelText {text:"/ "+total;color:"#64758b"}
                }
                RowLayout {
                    LabelText {text:clockText;Layout.fillWidth:true;color:"#546171"}
                    ActionButton {text:speed+"×";onClicked:{speed=speed===1?0.5:speed===0.5?0.25:speed===0.25?2:1;command("speed",0)}}
                }
                RowLayout {
                    ActionButton {text:"‹  上一帧";onClicked:command("seek",frame-1)}
                    ActionButton {text:"下一帧  ›";onClicked:command("seek",frame+1)}
                }
            }
            ListView {
                id:strip;Layout.fillWidth:true;Layout.fillHeight:true;clip:true;orientation:ListView.Horizontal;spacing:14;model:stills
                delegate:Item {
                    required property var modelData
                    width:Math.max(145,Math.min(280,(strip.width-14*(stills.length-1))/stills.length));height:strip.height
                    Image {x:4;y:4;width:parent.width-8;height:parent.height-40;source:modelData.source;cache:false;fillMode:Image.PreserveAspectCrop;clip:true}
                    Rectangle {width:parent.width;height:parent.height-32;color:"transparent";border.width:2;border.color:frame===modelData.fid?"#2059db":hit.containsMouse?"#acbdda":"transparent"}
                    LabelText {anchors.bottom:parent.bottom;width:parent.width;text:(modelData.fid+1)+"   "+modelData.label;color:frame===modelData.fid?"#2059db":"#273b53"}
                    MouseArea {id:hit;anchors.fill:parent;hoverEnabled:true;cursorShape:Qt.PointingHandCursor;onClicked:command("seek",modelData.fid)}
                }
                ScrollBar.horizontal:ScrollBar {}
            }
        }
    }
}
