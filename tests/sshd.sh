# Sourced by the tests. An ssh server that exists only for one test: reachable from this machine only, with its
# own keys and a home folder of its own. It never touches ~/.ssh or anybody's real data.

# start_sshd FOLDER SERVER_HOME: afterwards `ssh testhost` leads there.
start_sshd() {
    sshd=$(command -v sshd || echo /usr/sbin/sshd)
    [ -x "$sshd" ] || { echo "skipped: sshd is not installed"; exit 77; }
    ssh_dir=$1
    real_ssh=$(command -v ssh)
    mkdir -m 700 "$ssh_dir"
    ssh-keygen -q -t ed25519 -N '' -f "$ssh_dir/host_key"
    ssh-keygen -q -t ed25519 -N '' -f "$ssh_dir/user_key"

    # What a login on the server does. It also prints something, as many real ones do.
    cat > "$ssh_dir/login.sh" <<EOF
#!/bin/sh
export HOME="$2" PATH=/usr/bin:/bin LC_ALL=C.UTF-8
unset XDG_CONFIG_HOME XDG_DATA_HOME BIBTERM_DATA
cd
echo "Welcome to the server!"
exec "\${TEST_SHELL:-sh}" -c "\$SSH_ORIGINAL_COMMAND"
EOF
    # Put before the real ssh in PATH, because ssh takes its configuration from the real home folder.
    printf '#!/bin/sh\nexec "%s" -F "%s" "$@"\n' "$real_ssh" "$ssh_dir/config" > "$ssh_dir/ssh"
    chmod +x "$ssh_dir/login.sh" "$ssh_dir/ssh"

    tries=0
    while :; do
        tries=$((tries + 1))
        [ $tries -lt 10 ] || { echo "cannot start sshd:"; cat "$ssh_dir/log"; exit 1; }
        ssh_port=$((20000 + ($$ * 7 + tries * 997) % 30000))
        cat > "$ssh_dir/sshd_config" <<EOF
ListenAddress 127.0.0.1
Port $ssh_port
HostKey "$ssh_dir/host_key"
PidFile "$ssh_dir/pid"
AuthorizedKeysFile "$ssh_dir/user_key.pub"
StrictModes no
PasswordAuthentication no
KbdInteractiveAuthentication no
AcceptEnv TEST_SHELL
MaxStartups 100
ForceCommand "$ssh_dir/login.sh"
EOF
        "$sshd" -f "$ssh_dir/sshd_config" -E "$ssh_dir/log" || continue
        for wait in 1 2 3 4 5 6 7 8 9 10; do
            [ ! -s "$ssh_dir/pid" ] || break 2
            sleep 0.1
        done
    done
    echo "[127.0.0.1]:$ssh_port $(cut -d' ' -f1,2 "$ssh_dir/host_key.pub")" > "$ssh_dir/known_hosts"
    cat > "$ssh_dir/config" <<EOF
Host testhost
  HostName 127.0.0.1
  Port $ssh_port
  IdentityFile "$ssh_dir/user_key"
  IdentitiesOnly yes
  IdentityAgent none
  UserKnownHostsFile "$ssh_dir/known_hosts"
  GlobalKnownHostsFile none
  SendEnv TEST_SHELL
  # Settings for interactive use that must not disturb bibterm.
  RequestTTY yes
  RemoteCommand echo interactive
  LocalForward $ssh_port 127.0.0.1:1
EOF
    PATH=$ssh_dir:$PATH
}

stop_sshd() { [ ! -s "${ssh_dir:-/nonexistent}/pid" ] || kill "$(cat "$ssh_dir/pid")"; }
