# SPDX-License-Identifier: GPL-2.0-or-later
# Run with b320-font-quality-probe.exe --current in a throwaway Wine prefix.
# Set permanent HKCU\Control Panel\Desktop FontSmoothing (REG_SZ) to 0 and
# FontSmoothingType (REG_DWORD) to 2 first. Use the built loader/wine directly
# with WINELOADERNOEXEC=1 and the built wineserver. The default-quality
# pixels must include black but no gray or color.
set debuginfod enabled off
set disable-randomization off
set breakpoint pending on
break get_font_smoothing
commands
  silent
  set variable volatile_base_key = 0
  printf "b320: simulated missing volatile key\n"
  continue
end
run
