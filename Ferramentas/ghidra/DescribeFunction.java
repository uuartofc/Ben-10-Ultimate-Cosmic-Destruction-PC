//@category Ben10

import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileResults;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;
import java.nio.file.Files;
import java.nio.file.Path;

public class DescribeFunction extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] arguments = getScriptArgs();
        if (arguments.length != 2) {
            throw new IllegalArgumentException("Expected a guest address and a report path.");
        }
        Address address = toAddr(Long.parseUnsignedLong(arguments[0].replaceFirst("(?i)^0x", ""), 16));
        if (!currentProgram.getMemory().getExecuteSet().contains(address) || (address.getOffset() & 3) != 0) {
            throw new IllegalArgumentException("Expected an aligned address in an executable segment: " + address);
        }

        Function function = getFunctionContaining(address);
        if (function == null) {
            disassemble(address);
            function = createFunction(address, null);
        }
        if (function == null) {
            throw new IllegalStateException("Cannot define a function at " + address);
        }

        DecompInterface decompiler = new DecompInterface();
        try {
            if (!decompiler.openProgram(currentProgram)) {
                throw new IllegalStateException(decompiler.getLastMessage());
            }
            DecompileResults result = decompiler.decompileFunction(function, 20, monitor);
            if (!result.decompileCompleted() || result.getDecompiledFunction() == null) {
                throw new IllegalStateException(result.getErrorMessage());
            }
            Path output = Path.of(arguments[1]);
            String header = String.format("Program: %s%nLanguage: %s%nRequested: %s%nFunction: %s%n%n",
                currentProgram.getName(), currentProgram.getLanguageID(), address, function.getEntryPoint());
            Files.writeString(output, header + result.getDecompiledFunction().getC());
            println("Exported " + output);
        } finally {
            decompiler.dispose();
        }
    }
}
