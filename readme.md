### TCP Expo Congestion Control


------------------------------------------------------------

0. 

Install required packages:
``
    sudo apt update
    sudo apt install -y \
      build-essential \
      libncurses-dev \
      libelf-dev \
      libssl-dev \
      bison \
      flex \
      pkg-config \
      dwarves

    sudo apt install -y linux-source-5.15.0
``


    cd /usr/src
    sudo tar xf linux-source-5.15.0.tar.bz2
    sudo chown -R $USER:$USER linux-source-5.15.0

------------------------------------------------------------

1. Copy files into the kernel source tree

From the kernel source root:

    cd /usr/src/linux-source-5.15.0/net/ipv4
    mkdir tcp_expo
    cp /hw3/tcp_expo/* tcp_expo/

-->
    net/ipv4/tcp_expo/
      tcp_expo.c
      Kconfig.fragment
      Makefile.fragment

------------------------------------------------------------

2. Edit Kconfig

Edit:

    net/ipv4/Kconfig

Add at the bottom: where IF TCP_CONG_ADVANCED is:

    source "net/ipv4/tcp_expo/Kconfig.fragment"

------------------------------------------------------------

3. Add into the Makefile

Edit:

    net/ipv4/Makefile

Add:

    obj-$(CONFIG_TCP_EXPO) += tcp_expo/


5. Enable Expo in menuconfig 

From the kernel root where source is :

    make menuconfig

Navigate to:

    Networking support
      -> Networking options
        -> TCP: advanced congestion control
          -> TCP Expo congestion control

Select <M> (module)

------------------------------------------------------------

6. Build

```
make oldconfig
make prepare
make modules_prepare
```

To build only Expo, should done from kernel root source

    make -j$(nproc) M=net/ipv4/tcp_expo modules

------------------------------------------------------------

7. Load the module (if built as <M>)

    sudo insmod net/ipv4/tcp_expo/tcp_expo.ko

Verify:

    sysctl net.ipv4.tcp_available_congestion_control

------------------------------------------------------------

8. Enable Expo at runtime

    sudo sysctl -w net.ipv4.tcp_congestion_control=expo


- You can use build and change, first build then change scripts

------------------------------------------------------------

