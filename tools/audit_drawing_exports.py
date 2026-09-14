#!/usr/bin/env python3
"""Audit actual Carbon SVG/PDF physical strokes. Requires pypdf for PDF."""
import argparse
import math
from pathlib import Path
import xml.etree.ElementTree as ET


def svg_audit(path):
    root = ET.parse(path).getroot()
    width = float(root.attrib['width'].removesuffix('pt'))
    height = float(root.attrib['height'].removesuffix('pt'))
    _, _, vw, vh = map(float, root.attrib['viewBox'].split())
    scale = max(width / vw, height / vh)
    widths = []
    for node in root.iter():
        assert 'transform' not in node.attrib, f'{path}: unexpected transform needs explicit audit'
        if node.tag.endswith('path'):
            assert node.attrib.get('stroke') == '#000000'
            assert node.attrib.get('stroke-linecap') == 'round'
            assert node.attrib.get('stroke-linejoin') == 'round'
            value = float(node.attrib['stroke-width']) * scale
            assert 0 < value <= 1.000001, (path, value)
            widths.append(value)
    return len(widths), max(widths, default=0)


def multiply(a, b):
    return (a[0]*b[0]+a[2]*b[1], a[1]*b[0]+a[3]*b[1],
            a[0]*b[2]+a[2]*b[3], a[1]*b[2]+a[3]*b[3],
            a[0]*b[4]+a[2]*b[5]+a[4], a[1]*b[4]+a[3]*b[5]+a[5])


def maximum_scale(matrix):
    a,b,c,d,_,_ = matrix
    trace = a*a+b*b+c*c+d*d
    determinant = (a*d-b*c)**2
    return math.sqrt((trace+math.sqrt(max(0,trace*trace-4*determinant)))/2)


def pdf_audit(path):
    from pypdf import PdfReader
    from pypdf.generic import ContentStream
    reader = PdfReader(path)
    widths = []
    for page in reader.pages:
        assert list(map(float, page.mediabox)) == [0.,0.,1224.,792.]
        state = {'matrix': (1,0,0,1,0,0), 'width': 1., 'color': (0.,), 'cap': 0, 'join': 0}
        stack = []
        for operands, op in ContentStream(page.get_contents(), reader).operations:
            if op == b'q': stack.append(state.copy())
            elif op == b'Q': state = stack.pop()
            elif op == b'cm': state['matrix'] = multiply(state['matrix'], tuple(map(float, operands)))
            elif op == b'w': state['width'] = float(operands[0])
            elif op in (b'G', b'RG'): state['color'] = tuple(map(float, operands))
            elif op == b'K':
                assert tuple(map(float, operands)) == (0,0,0,1), 'Unexpected CMYK ink'
                state['color'] = (0.,)
            elif op == b'J': state['cap'] = int(operands[0])
            elif op == b'j': state['join'] = int(operands[0])
            elif op in (b'S',b's',b'B',b'B*',b'b',b'b*'):
                assert all(abs(c) < 1e-8 for c in state['color']), state['color']
                assert state['cap'] == state['join'] == 1, 'Strokes require round caps and joins'
                effective = state['width'] * maximum_scale(state['matrix']) * float(page.get('/UserUnit',1))
                assert 0 < effective <= 1.000001, effective
                widths.append(effective)
            elif op == b'Do':
                obj = page['/Resources']['/XObject'][operands[0]].get_object()
                assert obj.get('/Subtype') == '/Image', 'Unexpected form XObject needs recursive audit'
        assert not stack
    return len(reader.pages), len(widths), max(widths, default=0)


if __name__ == '__main__':
    parser=argparse.ArgumentParser();parser.add_argument('directory');args=parser.parse_args()
    directory=Path(args.directory)
    for path in sorted(directory.glob('*.svg')):
        print(path.name, svg_audit(path))
    print('drawings.pdf', pdf_audit(directory/'drawings.pdf'))
