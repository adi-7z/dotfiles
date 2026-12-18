#
# ~/.bash_profile
#

[[ -f ~/.bashrc ]] && . ~/.bashrc

# Scope the compatibility launcher to Niri logins from Ly.
if [[ $0 == /etc/ly/setup.sh && ${1-} == niri-session && -x $HOME/.local/libexec/ly/niri-session ]]; then
    export PATH="$HOME/.local/libexec/ly:$PATH"
fi
