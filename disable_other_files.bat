@echo off
chcp 65001 >nul
echo ========================================
echo 涓存椂绂佺敤鍏朵粬婧愭枃浠讹紙娣诲姞.bak 鍚庣紑锛�
echo ========================================
echo.

cd /d "%~dp0src"

:: 閲嶅懡鍚嶅叾浠� cpp 鏂囦欢
for %%f in (camera_manager.cpp dht22.cpp mqtt_client.cpp pm25.cpp sound_sensor.cpp utils.cpp wifi_manager.cpp) do (
    if exist "%%f" (
        ren "%%f" "%%f.bak"
        echo 鉁� 宸茬�佺敤锛�%%f
    )
)

echo.
echo ========================================
echo 瀹屾垚锛佺幇鍦ㄥ彧鏈� main.cpp 浼氳��缂栬瘧
echo ========================================
echo.
pause
