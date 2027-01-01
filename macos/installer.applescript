on run {volume}
  tell application "Finder"
    tell disk volume
      open
      set w to container window
      set current view of w to icon view
      set toolbar visible of w to false
      set statusbar visible of w to false
      set bounds of w to {240, 160, 900, 608}
      set o to icon view options of w
      set arrangement of o to not arranged
      set icon size of o to 96
      set text size of o to 13
      set background picture of o to file ".background:installer.png"
      set position of item "BloodyTube.app" of w to {160, 232}
      set position of item "Applications" of w to {500, 232}
      update without registering applications
      delay 1
      close
    end tell
  end tell
end run
