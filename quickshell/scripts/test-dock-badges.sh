for n in 1 2 3; do
    notify-send -a "Kitty" \
        -h string:desktop-entry:kitty \
        "Dock 角标测试 #$n" "测试第 $n 条通知"
done
