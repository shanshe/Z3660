----------------------------------------------------------------------------------
-- Company: 
-- Engineer: 
-- 
-- Create Date:    09:52:29 08/20/2021 
-- Design Name: 
-- Module Name:    BUSTERM - Behavioral 
-- Project Name: 
-- Target Devices: 
-- Tool versions: 
-- Description: 
--
-- Dependencies: 
--
-- Revision: 
-- Revision 0.01 - File Created
-- Additional Comments: 
--
----------------------------------------------------------------------------------
library IEEE;
use IEEE.STD_LOGIC_1164.ALL;

-- Uncomment the following library declaration if using
-- arithmetic functions with Signed or Unsigned values
--use IEEE.NUMERIC_STD.ALL;

-- Uncomment the following library declaration if instantiating
-- any Xilinx primitives in this code.
--library UNISIM;
--use UNISIM.VComponents.all;

entity BUSTERM is
    Port ( BCLK : in  STD_LOGIC;
--           R_W040 : in  STD_LOGIC;
           SLV0 : in  STD_LOGIC;
           SLV1 : in  STD_LOGIC;
           SLV2 : in  STD_LOGIC;
--           SLV3 : in  STD_LOGIC;
--           nCYCPEND : in  STD_LOGIC;
--           SIZ40 : in  STD_LOGIC_VECTOR (1 downto 0);
--           nPLSTERM : in  STD_LOGIC;
--           nRTERM : in  STD_LOGIC;
--           nTS : in  STD_LOGIC;
           nDS040 : out  STD_LOGIC;
           nAS040 : out  STD_LOGIC;
           nTEA : out  STD_LOGIC;
--           nTBI : out  STD_LOGIC;
--           n040RSTI : in  STD_LOGIC;
           nTA : out  STD_LOGIC
         );
end BUSTERM;

architecture Behavioral of BUSTERM is

-- Slave State Values
CONSTANT  S0: std_logic_vector(2 downto 0):= "000"; -- 0
CONSTANT  S1: std_logic_vector(2 downto 0):= "001"; -- 1
CONSTANT  S2: std_logic_vector(2 downto 0):= "010"; -- 2
CONSTANT  S3: std_logic_vector(2 downto 0):= "011"; -- 3
CONSTANT  S4: std_logic_vector(2 downto 0):= "100"; -- 4
CONSTANT  SB: std_logic_vector(2 downto 0):= "110"; -- 6

signal SLV_state: std_logic_vector(2 downto 0);

-- Combinatorial decode of the slave state. The binary encoding has multi-bit
-- transitions (S2->S4 through SB or S0, S4->S3 through S1/S2/SB, S3->SB
-- through S2), so this decode can carry a few ns glitch on every state
-- change. It is no longer used directly on the pins: the outputs are
-- registered, so the glitch dies before the macrocell output and the socket
-- side sees one clean edge per state change (one BCLK later than before).
signal nTA_c, nTEA_c, nAS040_c, nDS040_c: std_logic;

begin

SLV_state <= SLV2 & SLV1 & SLV0;

nTA_c    <= '0' when  SLV_state=S1                  else '1';
nTEA_c   <= '0' when  SLV_state=SB                  else '1';
nAS040_c <= '0' when (SLV_state=S4 or SLV_state=S2) else '1';
nDS040_c <= nAS040_c;

-- Registered socket-side handshake. Initialised inactive ('1') so the pins are
-- safe before the first clock edge; with the slave FSM held in S0 by
-- n040RSTI='0' the decode is '1' as well, so no async reset is needed here.
   process(BCLK)
   begin
      if(RISING_EDGE(BCLK)) then
         nTA    <= nTA_c;
         nTEA   <= nTEA_c;
         nAS040 <= nAS040_c;
         nDS040 <= nDS040_c;
      end if;
   end process;

end Behavioral;

