# The apps' own start commands (com.discordapp.Discord), for menus that list commands (dwl's: Alt+p).
# Last in PATH: an app never takes the place of a program of the system
case ":$PATH:" in *:/var/lib/flatpak/exports/bin:*) ;; *) export PATH="$PATH:/var/lib/flatpak/exports/bin" ;; esac
