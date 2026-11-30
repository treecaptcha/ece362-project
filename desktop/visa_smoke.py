"""List VISA serial resources or check identification, waveform, and UART capture."""

import argparse
from contextlib import closing
import json
import sys

IDENTITY = "ECE362,RP2350-DIGITAL-ANALYZER,PROTOCOL,0.2"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("resource", nargs="?", help="VISA address, e.g. ASRL5::INSTR")
    parser.add_argument("--auto", action="store_true", help="Probe VISA serial ports with *IDN?")
    args = parser.parse_args()
    if args.auto and args.resource:
        parser.error("Choose either --auto or a VISA address.")

    try:
        import pyvisa
        from pyvisa.constants import ControlFlow, LineState, ResourceAttribute, SerialTermination
    except ImportError:
        print("Install PyVISA with: python -m pip install pyvisa", file=sys.stderr)
        return 1

    def identify(device, timeout):
        device.timeout = timeout
        device.flow_control = ControlFlow.none
        device.end_input = SerialTermination.termination_char
        device.end_output = SerialTermination.none
        device.read_termination = "\n"
        device.write_termination = "\n"
        device.set_visa_attribute(ResourceAttribute.asrl_dtr_state, LineState.asserted)
        return device.query("*IDN?")

    try:
        # Use the installed native VISA library for this smoke test.
        with closing(pyvisa.ResourceManager("@ivi")) as manager:
            resource = args.resource
            if resource is None:
                resources = manager.list_resources("ASRL?*::INSTR")
                if not args.auto:
                    print("\n".join(resources) or "No VISA serial resources found.")
                    return 0 if resources else 1

                for candidate in resources:
                    try:
                        with closing(manager.open_resource(candidate)) as device:
                            identity = identify(device, 500)
                    except (pyvisa.errors.VisaIOError, OSError, UnicodeError):
                        continue
                    if identity == IDENTITY:
                        resource = candidate
                        break
                if resource is None:
                    raise ValueError("Analyzer did not answer on any listed VISA serial resource.")
                print(f"Found analyzer on {resource}")

            with closing(manager.open_resource(resource)) as device:
                identity = identify(device, 2000)
                if identity != IDENTITY:
                    raise ValueError(f"Unexpected identification: {identity!r}")
                print(identity)

                waveform = json.loads(device.query("WAVEFORM?"))
                if waveform.get("mode") != "waveform" or waveform.get("edges") != [
                    [10, 16, 1], [20, 17, 0], [35, 16, 0]
                ]:
                    raise ValueError(f"Unexpected waveform: {waveform!r}")
                print(f"Waveform: {len(waveform['edges'])} edges")

                try:
                    started = json.loads(device.query("START UART 115200 8 N 1"))
                    packet = json.loads(device.query("PROTOCOL?"))
                    if any(reply.get("protocol") != "UART" or not isinstance(reply.get("records"), list)
                           for reply in (started, packet)):
                        raise ValueError("Unexpected UART capture reply")
                    print(f"UART: {len(started['records']) + len(packet['records'])} records")
                finally:
                    if device.query("STOP") != "OK":
                        raise ValueError("Firmware did not acknowledge STOP")
    except (pyvisa.errors.VisaIOError, OSError, ValueError, AttributeError, KeyError, TypeError) as error:
        print(f"VISA smoke test failed: {error}", file=sys.stderr)
        return 1

    print("PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
