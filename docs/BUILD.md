# Build and install (Ubuntu 24.04, no Windows needed)

```bash
sudo apt install clang-18 clang-tools-18 lld-18 llvm-18 python3-venv unzip curl g++
./build.sh    # first run downloads about 900 MB from nuget.org and GitHub into .deps (allow 6 GB)
./sign.sh     # makes a private self-signed certificate once, then signs
```

Result: `build/RokoriXbox-signed.msix`. Keep `signing/` private.
The SDK and VC packages are Microsoft's, under Microsoft's licences: use them, do not redistribute them.

## Install on the Xbox

1. In Developer Mode, open Dev Home, enable Remote Access (Device Portal) and set a username and password. Note the address, `https://<xbox-ip>:11443`.
2. From Ubuntu. The console uses its own certificate, so pin it instead of skipping the check. Compare the value with the certificate your browser shows for the Device Portal page:
   ```bash
   X=<xbox-ip>:11443; U=<name>
   PIN=$(openssl s_client -connect $X </dev/null 2>/dev/null | openssl x509 -outform der | sha256sum | cut -d' ' -f1); echo $PIN
   read -rsp 'Device Portal password: ' OPENAPPX_DEVICE_PASSWORD; export OPENAPPX_DEVICE_PASSWORD
   .deps/venv/bin/openappx deploy --device https://$X --user $U --pin-sha256 $PIN --install-cert signing/dev.cer
   .deps/venv/bin/openappx deploy --device https://$X --user $U --pin-sha256 $PIN --package build/RokoriXbox-signed.msix
   ```
   Or upload the `.msix` on the Device Portal page. These steps have not been tried on your console yet.
3. In Dev Home, highlight the app, press View, open its details and set **App type** to **Game**. Otherwise it gets far less memory.
4. Start it and choose **Start Rokori**. The first time it downloads Rokori's official app (316 MB) and unpacks it. Nothing needs to be uploaded by hand.
5. Download `report.txt` from the app's LocalState folder in Device Portal's file explorer. It is written line by line, so it survives a crash. Starting the app again renames it to `report-previous.txt`.
