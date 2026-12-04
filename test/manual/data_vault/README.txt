Trying adaptive (DTT) tables on Linux without changing the firmware
==================================================================

thermald reads the data vault (GDDV) with the adaptive tables from the
firmware (ACPI, the int3400 data_vault file), or, when it exists, from

	/lib/firmware/intel/dtt/dtt_data_vault_<A>_<B>_<C>_<D>.bin

where A-D are CRC32s of the DMI sys_vendor, product_family,
product_name and product_sku. That file then replaces the firmware's
vault completely. thermald only reads it if thermald-features.xml has
<DataVaultFromFileSystem>1</DataVaultFromFileSystem> (the default), and
only if it is owned by root, not writable by group or others, a regular
file and at most 512 KB.

thermald_vault.py turns a vault into JSON and back, so the tables can be
read, edited and tried, here or on another machine:

	./thermald_vault.py export -o mine.json      # this machine (as root)
	./thermald_vault.py export vault.bin -o mine.json
	./thermald_vault.py show mine.json           # readable summary
	cp mine.json edited.json; $EDITOR edited.json
	./thermald_vault.py diff mine.json edited.json
	./thermald_vault.py check edited.json        # thermald's own parser
	sudo ./thermald_vault.py install edited.json --restart
	sudo ./thermald_vault.py uninstall --restart # back to the firmware's
	./thermald_vault.py name                     # the file name used here
	sudo ./thermald_vault.py set-oem 0 3         # try an OEM mode, see below
	./thermald_vault.py build edited.json -o edited.bin

Arguments that take a description also take a vault file (.bin).
"check" needs test/unit/build/gddv_dump (make -C test/unit), which is
thermald's own parser; install, uninstall and export from sysfs need
root. thermald logs "Loading data vault from a file" when it used the
file, and "Look for File name:..." with the name it looked for.

The JSON format
---------------

	{
	 "format": "thermald-dtt-vault/1",
	 "comment": "...",
	 "items": [
	  {"key": "/participants/TCPU.D0/ppcc", "value_type": 7,
	   "ppcc": {"revision": 2, "limits": [...]}},
	  {"key": "/shared/tables/psvt/open", "value_type": 7,
	   "psvt": {"version": 2, "entries": [...]}},
	  {"key": "/features/hwpf", "value_type": 8, "raw": "<base64>"},
	  ...
	 ]
	}

Every item of the vault is listed, in order, with its key. An item thermald
uses has one table field, decoded: psvt, itmt, itmt3, apct, apat, appc,
ppcc, vsct, vspt, idsp, trippoint, _trt. Any other item is kept as "raw"
(base64). An unchanged export builds back into the same items, and
editing a table changes only that item; a vault's other contents (its
compression, nested segments, header comment) are not kept: build writes
one uncompressed vault with all items, which thermald reads the same way.

Units: temperatures in degrees C with one decimal (stored as deci-Kelvin),
except APCT Temperature condition arguments, which stay deci-Kelvin
(degrees C x 10 + 2732); power in mW; PSVT sample periods in 0.1 s; PPCC
time windows in ms; VSCT coefficients in 1/1000; FOR timers (APCT Time
conditions) in s. A PSVT limit is "MAX", "MIN", a number (mW), or a
string holding the number, as the firmware stored it.

The tables, briefly:

  PPCC  TCPU.D0 power limit ranges: index 0 PL1, 1 PL2.
  APCT  condition sets: the first set whose conditions all match selects
        its target. A condition is followed by its operation, AND or FOR;
        FOR is followed by a Time condition (seconds the previous
        condition must hold) and then at least one more condition.
  APAT  what each target does: PSVT or ITMT <table name>, PL1MAX, PL1MIN,
        PL2PowerLimit, NotifyPlatform <IMOK argument>, ...
  PSVT  passive trips: source (TCPU) limited by a sensor (target) from a
        temperature, with step size and limit/unlimit coefficients. The
        default table is IETM.D0 (/participants/IETM.D0/psvt).
  ITMT  skin trips with a PL1 range; thermald only uses them if IDSP has
        the ITMT (or ITMT3) UUID.
  VSCT, VSPT  virtual sensors: weighted sums of sensors, polling periods.

Simulating OEM conditions
-------------------------

Targets often depend on OEM variables (ODVP, conditions Oem0-Oem5 and
the OEM conditions from ID 0x1000), which the firmware or OEM software
sets, e.g. for a thermal mode. To try such targets, thermald can be told
to use another value, through D-Bus, until cleared or restarted:

	sudo ./thermald_vault.py set-oem 0 3     # Oem0 (odvp0) = 3
	sudo ./thermald_vault.py set-oem 6 1     # condition 0x1000 (odvp6) = 1
	sudo ./thermald_vault.py clear-oem

This needs thermald in adaptive mode with --dbus-enable and
<DbusControl>1</DbusControl> in thermald-features.xml (off by default);
the D-Bus policy allows only root. The methods are SetOemCondition(u
index, i value) and ClearOemConditions() on org.freedesktop.thermald.
"show" lists OEM conditions from 0x1000 as Oem(odvpN).

Examples
--------

examples/*.json are synthetic: they use the structure and conventions of
real vaults but no OEM's tables. examples/make_examples.py writes them;
change an example there and run it. The regression scenario
vault_file_examples installs each one in a VM, checks that thermald
selects the target it describes, and switches the OEM mode examples with
set-oem and clear-oem.

  example                 what it shows / try it (after install --restart)
  01_default_psvt         only the default PSVT and the PPCC
  02_psvt_interpolation   several entries on one sensor, interpolated
  03_lid_targets          targets by lid state: close the lid
  04_power_source_targets targets on AC and on battery: unplug
  05_power_slider_targets targets by power-profiles-daemon profile:
                          powerprofilesctl set power-saver
  06_oem_mode_itmt        OEM modes through Oem0 (ODVP0), ITMT tables:
                          sudo ./thermald_vault.py set-oem 0 3, clear-oem
  07_itmt3                an ITMT version 3 table
  08_temperature_timer    a target after a temperature held for 60 s
  09_virtual_sensor       a virtual sensor used by a PSVT entry
  10_notify_platform      NotifyPlatform targets (IETM.IMOK): unplug
  11_oem_variable_modes   modes by an OEM variable from the OEM condition
                          range (condition 0x1004 = odvp10), also by power
                          source: sudo ./thermald_vault.py set-oem 10 1
                          (quiet), 2 (balanced), 3 (performance), clear-oem

The set-oem steps need thermald with --dbus-enable and DbusControl 1
(see "Simulating OEM conditions"). thermald logs the selected target as
"Target Name:<name>"; "set_int3400 target <name>" names the PSVT it
installs.

Firmware vaults are OEM data: keep exported vaults and their JSON out of
the repository. The unit tests can check real vaults kept elsewhere:

	THD_VAULT_DIR=/private/vaults pytest test/unit/test_dtt_vault.py

Without a real machine
----------------------

To try another machine's tables on a development system:

1. Create test zones named like the sensors the tables use, e.g. SEN2:

	make -C ../../module
	sudo insmod ../../module/thermald_test_kern_module.ko zone_names=SEN2

2. Install the vault: sudo ./thermald_vault.py install their.bin
   (test_data_vault.bin here is a sample).

3. Use emul_temp of the SEN2 zone to simulate its temperature.

gddv_tests/ has an older JSON to data vault generator (gddv_test_gen.py)
for PSVT tables only. The automated tests build vaults with
test/regression/lib/gddv.py; dtt_vault.py reads and writes every table
thermald uses.
