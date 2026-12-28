# PROJECT:    RC95-OS installation media
# LICENSE:    GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:    Shared boot and installation WIM root directory layout
# COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>

# Directory grafts use an empty source directory. They must be present in
# the WIM metadata even when no payload file is registered below them.
function(add_wim_root_layout _empty_directory)
    foreach(_directory IN ITEMS
            "Users/Default"
            "Users/Default/AppData"
            "Users/Default/AppData/Local"
            "Users/Default/AppData/Local/Temp"
            "Users/Default/AppData/Local/Microsoft/Windows/INetCookies"
            "Users/Default/AppData/Local/Microsoft/Windows/INetCache"
            "Users/Default/AppData/Local/Microsoft/Windows/History"
            "Users/Default/AppData/LocalLow"
            "Users/Default/AppData/Roaming"
            "Users/Default/AppData/Roaming/Microsoft/Internet Explorer/Quick Launch"
            "Users/Default/AppData/Roaming/Microsoft/Windows/Network Shortcuts"
            "Users/Default/AppData/Roaming/Microsoft/Windows/Printer Shortcuts"
            "Users/Default/AppData/Roaming/Microsoft/Windows/Recent"
            "Users/Default/AppData/Roaming/Microsoft/Windows/SendTo"
            "Users/Default/AppData/Roaming/Microsoft/Windows/Burn/Burn"
            "Users/Default/AppData/Roaming/Microsoft/Windows/Start Menu/Programs"
            "Users/Default/AppData/Roaming/Microsoft/Windows/Start Menu/Programs/Administrative Tools"
            "Users/Default/AppData/Roaming/Microsoft/Windows/Start Menu/Programs/Startup"
            "Users/Default/Desktop"
            "Users/Default/Documents"
            "Users/Default/Downloads"
            "Users/Default/Favorites"
            "Users/Default/Music"
            "Users/Default/Pictures"
            "Users/Default/Templates"
            "Users/Default/Videos"
            "Users/Public"
            "Users/Public/Desktop"
            "Users/Public/Documents"
            "Users/Public/Downloads"
            "Users/Public/Favorites"
            "Users/Public/Music"
            "Users/Public/Pictures"
            "Users/Public/Templates"
            "Users/Public/Videos"
            "Program Files/Internet Explorer"
            "Program Files/Windows NT"
            "Program Files/Windows NT/Accessories")
        add_wim_file("" "${_empty_directory}" "${_directory}")
    endforeach()
endfunction()
