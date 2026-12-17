tell application "Finder"
    tell disk "Aviateur"
        open
        set current view of container window to icon view
        set toolbar visible of container window to false
        set statusbar visible of container window to false
        set the bounds of container window to {400, 100, 880, 400}
        set theViewOptions to the icon view options of container window
        set arrangement of theViewOptions to not arranged
        set icon size of theViewOptions to 96
        set text size of theViewOptions to 12
        set label position of theViewOptions to bottom
        
        make new alias file at container window to POSIX file "/Applications" with properties {name:"Applications"}
        set position of item "Applications" of container window to {380, 150}
        set position of item "Aviateur.app" of container window to {100, 150}
        
        update without registering applications
        delay 2
        close
    end tell
end tell
