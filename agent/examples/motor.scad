// Illustrative shaft motor for third-angle drawings. Units in mm.
// Shaft points toward the front (-Y). Z is up.
$fn = 48;

module axial(y, length, diameter) {
    translate([0,y,0]) rotate([-90,0,0]) cylinder(h=length,d=diameter);
}

module shell(y, length, size, radius) {
    hull() for (x=[-1,1],z=[-1,1])
        translate([x*(size/2-radius),0,z*(size/2-radius)])
            axial(y,length,2*radius);
}

module motor() {
    difference() {
        union() {
            shell(0, 4, 44, 4);
            shell(3.9, 2.1, 40, 4);
            shell(5.9, 29.2, 42, 5);
            shell(35, 2, 40, 4);
            shell(36.9, 5.1, 43, 4);
            axial(-2.5, 3, 34);
            axial(-4, 2, 15);
            axial(-5, 2, 10);
            axial(-21, 18, 8);
            axial(41, 3, 30);
            axial(43, 2, 25);
            translate([-8, 25, 18]) cube([16,16,6]);
            for (x=[-9,9]) translate([x,16,20]) {
                translate([-7,-6,0]) cube([14,12,3]);
                cylinder(h=7,d=12,$fn=6);
                cylinder(h=10,d=9);
            }
        }
        for(x=[-17,17],z=[-17,17]) translate([x,0,z]) {
            axial(-1,45,3.3);
            axial(-1,2,5.5);
            axial(40.8,3,5.5);
        }
        translate([-1.2,-22,2.8]) cube([2.4,14,3]);
        axial(-22,6,2.6);
        for(x=[-9,9]) translate([x,16,25]) cylinder(h=6,d=6);
    }
}

motor();
